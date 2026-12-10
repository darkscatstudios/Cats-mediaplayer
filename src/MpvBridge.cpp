#include "MpvBridge.h"

#include <mpv/client.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <locale>
#include <sstream>

using namespace std::chrono_literals;

// ============================================================
// Utilidades
// ============================================================
namespace {

const wchar_t* kVideoClass = L"CatsVideoSurfaceClass";
const wchar_t* kMsgClass   = L"CatsMpvMessageClass";

// IDs de propiedades observadas
enum ObsId : uint64_t {
    OBS_TIME = 1, OBS_DURATION, OBS_PAUSE, OBS_FILENAME,
    OBS_AUDIO_CODEC, OBS_VIDEO_CODEC, OBS_EOF,
    OBS_AB_LOOP_A, OBS_AB_LOOP_B,
    OBS_TRACK_LIST,
    OBS_TITLE          // media-title: en streams incluye el título ICY de la canción
};

std::wstring Utf8ToWide(const char* s) {
    if (!s || !*s) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');   // incluye el terminador
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    w.resize(static_cast<size_t>(n - 1));            // lo quitamos del resultado
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                                nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                        s.data(), n, nullptr, nullptr);
    return s;
}

// Escapa comillas, barras y caracteres de control para meter texto en JSON
std::wstring JsonEscape(const std::wstring& in) {
    std::wstring out;
    out.reserve(in.size() + 8);
    for (wchar_t c : in) {
        switch (c) {
            case L'"':  out += L"\\\""; break;
            case L'\\': out += L"\\\\"; break;
            case L'\n': out += L"\\n";  break;
            case L'\r': out += L"\\r";  break;
            case L'\t': out += L"\\t";  break;
            default:
                if (c < 0x20) {
                    wchar_t buf[8];
                    swprintf(buf, 8, L"\\u%04x", (unsigned)c);
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

// Número con punto decimal SIEMPRE (independiente de la configuración regional)
std::wstring Num(double v, int precision = 3) {
    if (!std::isfinite(v)) v = 0.0;
    std::wostringstream ss;
    ss.imbue(std::locale::classic());
    ss << std::fixed << std::setprecision(precision) << v;
    return ss.str();
}

std::wstring State(const wchar_t* s) {
    return std::wstring(L"{\"accion\":\"mpvStateChanged\",\"state\":\"") + s + L"\"}";
}

LRESULT CALLBACK VideoWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_DROPFILES: {
            auto* self = reinterpret_cast<MpvBridge*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (self) self->OnDropFiles(reinterpret_cast<HDROP>(wp));
            DragFinish(reinterpret_cast<HDROP>(wp));
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;  // mpv pinta su propia ventana hija
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT r;
            GetClientRect(hwnd, &r);
            FillRect(hdc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

void MpvBridge::RegisterClasses() {
    static bool done = false;
    if (done) return;
    HINSTANCE hi = GetModuleHandleW(nullptr);

    WNDCLASSEXW vc = {};
    vc.cbSize = sizeof(vc);
    vc.style = CS_HREDRAW | CS_VREDRAW;
    vc.lpfnWndProc = VideoWndProc;
    vc.hInstance = hi;
    vc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    vc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    vc.lpszClassName = kVideoClass;
    RegisterClassExW(&vc);

    WNDCLASSEXW mc = {};
    mc.cbSize = sizeof(mc);
    mc.lpfnWndProc = MsgWndProc;
    mc.hInstance = hi;
    mc.lpszClassName = kMsgClass;
    RegisterClassExW(&mc);

    done = true;
}

LRESULT CALLBACK MpvBridge::MsgWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MPV_FLUSH) {
        auto* self = reinterpret_cast<MpvBridge*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self) self->Flush();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ============================================================
// Constructor / Destructor
// ============================================================
MpvBridge::MpvBridge() = default;

MpvBridge::~MpvBridge() {
    Shutdown();
}

// ============================================================
// Inicialización
// ============================================================
bool MpvBridge::Initialize(HWND parentHwnd, SendToWebViewFn sendFn) {
    if (m_mpv) return true;  // ya inicializado

    m_parentHwnd = parentHwnd;
    m_send = std::move(sendFn);

    RegisterClasses();
    HINSTANCE hi = GetModuleHandleW(nullptr);

    // 1. Ventana solo-mensajes: permite pasar eventos del hilo de mpv al hilo de UI
    m_hwndMsg = CreateWindowExW(0, kMsgClass, L"", 0, 0, 0, 0, 0,
                                HWND_MESSAGE, nullptr, hi, nullptr);
    if (!m_hwndMsg) return false;
    SetWindowLongPtrW(m_hwndMsg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

    // 2. Superficie de vídeo (hija, oculta al principio)
    m_hwndVideo = CreateWindowExW(
        0, kVideoClass, L"",
        WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        0, 0, 100, 100, parentHwnd, nullptr, hi, nullptr);
    if (!m_hwndVideo) { Shutdown(); return false; }
    SetWindowLongPtrW(m_hwndVideo, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    DragAcceptFiles(m_hwndVideo, TRUE);   // permitir soltar archivos sobre el vídeo

    // 3. Handle de mpv
    m_mpv = mpv_create();
    if (!m_mpv) { Shutdown(); return false; }

    auto opt = [this](const char* k, const char* v) { mpv_set_option_string(m_mpv, k, v); };

    // Aislarnos de cualquier mpv.conf / script del usuario
    opt("config", "no");
    opt("load-scripts", "no");

    // Ventana de destino
    opt("wid", std::to_string(static_cast<long long>(reinterpret_cast<intptr_t>(m_hwndVideo))).c_str());

    // Vídeo
    opt("vo", "gpu-next");
    opt("gpu-api", "d3d11");
    opt("hwdec", "auto-safe");
    opt("scale", "ewa_lanczossharp");
    opt("dscale", "mitchell");
    opt("cscale", "ewa_lanczossoft");
    opt("deband", "yes");
    opt("tone-mapping", "bt.2390");
    opt("hdr-compute-peak", "yes");
    opt("video-sync", "audio");

    // Audio: WASAPI. Exclusivo DESACTIVADO por defecto (ver SetAudioExclusive):
    // el exclusivo bloquea el dispositivo para el resto del sistema y choca con
    // el motor FFmpeg+WASAPI si los dos abren el mismo dispositivo.
    opt("ao", "wasapi");
    opt("audio-exclusive", "no");
    opt("audio-channels", "auto-safe");   // no forzar downmix a estéreo
    opt("audio-samplerate", "0");         // 0 = frecuencia del fichero (sin remuestreo por mpv)
    // audio-format se deja sin fijar a propósito: así mpv conserva el formato nativo
    // (16/24 bit enteros) en vez de pasar todo por float32.

    // Sin OSD ni controles: la UI está en HTML
    opt("osc", "no");
    opt("osd-level", "0");
    opt("input-default-bindings", "no");
    opt("input-vo-keyboard", "no");
    opt("input-cursor", "no");
    opt("cursor-autohide", "no");
    opt("keep-open", "yes");              // al acabar se pausa; avisamos con eof-reached
    opt("idle", "yes");
    opt("force-window", "no");

    // Subtítulos
    opt("sub-ass-override", "no");
    opt("sub-scale-with-window", "yes");
    opt("sub-auto", "fuzzy");             // carga .srt/.ass junto al vídeo

    // 4. Inicializar
    if (mpv_initialize(m_mpv) < 0) {
        mpv_terminate_destroy(m_mpv);
        m_mpv = nullptr;
        Shutdown();
        return false;
    }

    // Logs de mpv → OutputDebugString (muy útil para errores de WASAPI/hwdec)
    mpv_request_log_messages(m_mpv, "warn");

    // 5. Propiedades observadas
    mpv_observe_property(m_mpv, OBS_TIME,        "time-pos",         MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, OBS_DURATION,    "duration",         MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, OBS_PAUSE,       "pause",            MPV_FORMAT_FLAG);
    mpv_observe_property(m_mpv, OBS_FILENAME,    "filename",         MPV_FORMAT_STRING);
    mpv_observe_property(m_mpv, OBS_AUDIO_CODEC, "audio-codec-name", MPV_FORMAT_STRING);
    mpv_observe_property(m_mpv, OBS_VIDEO_CODEC, "video-codec",      MPV_FORMAT_STRING);
    mpv_observe_property(m_mpv, OBS_EOF,         "eof-reached",      MPV_FORMAT_FLAG);
    // A-B loop nativo de mpv
    mpv_observe_property(m_mpv, OBS_AB_LOOP_A,   "ab-loop-a",        MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, OBS_AB_LOOP_B,   "ab-loop-b",        MPV_FORMAT_DOUBLE);
    // Lista de pistas (audio / subtítulos)
    mpv_observe_property(m_mpv, OBS_TRACK_LIST,  "track-list",       MPV_FORMAT_NODE);
    // Título "en vivo": en radio cambia con cada canción (ICY metadata)
    mpv_observe_property(m_mpv, OBS_TITLE,       "media-title",      MPV_FORMAT_STRING);

    // 6. Hilo de eventos
    m_running = true;
    m_eventThread = std::thread(&MpvBridge::EventLoop, this);
    return true;
}

void MpvBridge::Shutdown() {
    m_running = false;

    if (m_mpv) mpv_wakeup(m_mpv);
    if (m_eventThread.joinable()) m_eventThread.join();

    if (m_mpv) {
        mpv_terminate_destroy(m_mpv);
        m_mpv = nullptr;
    }
    if (m_hwndVideo) { DestroyWindow(m_hwndVideo); m_hwndVideo = nullptr; }
    if (m_hwndMsg)   { DestroyWindow(m_hwndMsg);   m_hwndMsg = nullptr; }

    std::lock_guard<std::mutex> lock(m_queueMutex);
    m_queue.clear();
}

// ============================================================
// Cola hacia el hilo de UI
// ============================================================
void MpvBridge::Post(std::wstring json) {
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_queue.push_back(std::move(json));
    }
    // Un solo PostMessage pendiente a la vez (evita inundar la cola de mensajes)
    if (!m_flushPending.exchange(true) && m_hwndMsg) {
        PostMessageW(m_hwndMsg, WM_MPV_FLUSH, 0, 0);
    }
}

void MpvBridge::Flush() {
    std::vector<std::wstring> batch;
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_flushPending = false;
        batch.swap(m_queue);
    }
    if (!m_send) return;
    for (const auto& j : batch) m_send(j);
}

// ============================================================
// Hilo de eventos
// ============================================================
void MpvBridge::EventLoop() {
    auto lastStats = std::chrono::steady_clock::now();
    while (m_running.load()) {
        mpv_event* ev = mpv_wait_event(m_mpv, 0.25);
        // Cada 500 ms enviamos stats si hay algo reproduciéndose
        auto now = std::chrono::steady_clock::now();
        if (m_playing.load() && now - lastStats > 500ms) {
            SendStats(false);
            lastStats = now;
        }
        if (!ev || ev->event_id == MPV_EVENT_NONE) continue;
        if (ev->event_id == MPV_EVENT_SHUTDOWN) break;
        HandleMpvEvent(ev);
    }
}

void MpvBridge::SendPosition(bool force) {
    auto now = std::chrono::steady_clock::now();
    if (!force && now - m_lastPosSent < 250ms) return;   // time-pos llega a cada frame
    m_lastPosSent = now;
    Post(L"{\"accion\":\"mpvPosition\",\"pos\":" + Num(m_position.load()) +
         L",\"dur\":" + Num(m_duration.load()) + L"}");
}

void MpvBridge::SendStats(bool force) {
    if (!m_mpv) return;
    if (!m_playing.load() && !force) return;

    auto get_d = [this](const char* name, double def = 0.0) -> double {
        double v = def;
        if (mpv_get_property(m_mpv, name, MPV_FORMAT_DOUBLE, &v) < 0) return def;
        return v;
    };
    auto get_i = [this](const char* name, int64_t def = 0) -> int64_t {
        int64_t v = def;
        if (mpv_get_property(m_mpv, name, MPV_FORMAT_INT64, &v) < 0) return def;
        return v;
    };

    double fps          = get_d("estimated-vf-fps", 0.0);
    if (fps <= 0.0) fps = get_d("container-fps", 0.0);
    double videoBitrate = get_d("video-bitrate", 0.0);
    int64_t frameDrops  = get_i("frame-drop-count", 0) + get_i("decoder-frame-drop-count", 0);
    double cacheDur     = get_d("demuxer-cache-duration", 0.0);
    double speed        = get_d("speed", 1.0);

    std::wstring json = L"{\"accion\":\"mpvStats\"";
    json += L",\"fps\":"          + Num(fps, 1);
    json += L",\"videoBitrate\":" + Num(videoBitrate, 0);
    json += L",\"drops\":"        + std::to_wstring(frameDrops);
    json += L",\"cache\":"        + Num(cacheDur, 2);
    json += L",\"speed\":"        + Num(speed, 2);
    json += L",\"w\":"            + std::to_wstring(m_videoW.load());
    json += L",\"h\":"            + std::to_wstring(m_videoH.load());
    json += L"}";
    Post(json);
}

void MpvBridge::UpdateVideoSize() {
    // Se leen ancho y alto a la vez: así nunca se mezcla un ancho nuevo con un alto viejo.
    int64_t w = 0, h = 0;
    if (mpv_get_property(m_mpv, "video-params/w", MPV_FORMAT_INT64, &w) < 0) w = 0;
    if (mpv_get_property(m_mpv, "video-params/h", MPV_FORMAT_INT64, &h) < 0) h = 0;
    if (w <= 0 || h <= 0) w = h = 0;

    m_videoW = static_cast<int>(w);
    m_videoH = static_cast<int>(h);
    if (m_videoW.load() == m_postedW && m_videoH.load() == m_postedH) return;
    m_postedW = m_videoW.load();
    m_postedH = m_videoH.load();

    Post(L"{\"accion\":\"mpvVideoSize\",\"w\":" + std::to_wstring(m_postedW) +
         L",\"h\":" + std::to_wstring(m_postedH) + L"}");
}

void MpvBridge::PostTrackListJson(mpv_node* node) {
    if (!node || node->format != MPV_FORMAT_NODE_ARRAY || !node->u.list) return;

    std::wstring audioJson, subsJson;
    bool firstAudio = true, firstSub = true;

    for (int i = 0; i < node->u.list->num; ++i) {
        mpv_node& item = node->u.list->values[i];
        if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list) continue;

        int64_t id = 0;
        std::string type, title, lang, codec;
        bool selected = false, isDefault = false;

        for (int j = 0; j < item.u.list->num; ++j) {
            const char* k = item.u.list->keys[j];
            mpv_node& v = item.u.list->values[j];
            if (!k) continue;

            std::string key(k);
            if      (key == "id"       && v.format == MPV_FORMAT_INT64)  id = v.u.int64;
            else if (key == "type"     && v.format == MPV_FORMAT_STRING) type = v.u.string ? v.u.string : "";
            else if (key == "title"    && v.format == MPV_FORMAT_STRING) title = v.u.string ? v.u.string : "";
            else if (key == "lang"     && v.format == MPV_FORMAT_STRING) lang = v.u.string ? v.u.string : "";
            else if (key == "codec"    && v.format == MPV_FORMAT_STRING) codec = v.u.string ? v.u.string : "";
            else if (key == "selected" && v.format == MPV_FORMAT_FLAG)   selected = v.u.flag != 0;
            else if (key == "default"  && v.format == MPV_FORMAT_FLAG)   isDefault = v.u.flag != 0;
        }

        if (type != "audio" && type != "sub") continue;

        std::wstring entry = L"{";
        entry += L"\"id\":"      + std::to_wstring(id);
        entry += L",\"title\":\"" + JsonEscape(Utf8ToWide(title.c_str())) + L"\"";
        entry += L",\"lang\":\""  + JsonEscape(Utf8ToWide(lang.c_str()))  + L"\"";
        entry += L",\"codec\":\"" + JsonEscape(Utf8ToWide(codec.c_str())) + L"\"";
        entry += L",\"selected\":" + std::wstring(selected ? L"true" : L"false");
        entry += L",\"isDefault\":" + std::wstring(isDefault ? L"true" : L"false");
        entry += L"}";

        if (type == "audio") {
            if (!firstAudio) audioJson += L",";
            audioJson += entry;
            firstAudio = false;
        } else {
            if (!firstSub) subsJson += L",";
            subsJson += entry;
            firstSub = false;
        }
    }

    std::wstring json = L"{\"accion\":\"mpvTracks\",\"audio\":[" + audioJson +
                        L"],\"subs\":[" + subsJson + L"]}";
    Post(json);
}

void MpvBridge::HandleMpvEvent(mpv_event* ev) {
    switch (ev->event_id) {

        case MPV_EVENT_START_FILE:
            m_playing = true;
            m_position = 0.0;
            m_duration = 0.0;
            m_videoW = 0;
            m_videoH = 0;
            m_postedW = m_postedH = -1;   // fuerza a avisar del tamaño del fichero nuevo
            Post(State(L"loading"));
            break;

        case MPV_EVENT_FILE_LOADED:
            Post(State(L"loaded"));
            Post(State(m_paused.load() ? L"paused" : L"playing"));
            UpdateVideoSize();            // audio sin vídeo → avisa 0x0
            break;

        case MPV_EVENT_VIDEO_RECONFIG:
            UpdateVideoSize();
            break;

        case MPV_EVENT_PLAYBACK_RESTART:   // termina un seek: posición final exacta
            SendPosition(true);
            break;

        case MPV_EVENT_END_FILE: {
            auto* ef = static_cast<mpv_event_end_file*>(ev->data);
            const wchar_t* reason = L"stop";
            std::wstring error;
            if (ef) {
                switch (ef->reason) {
                    case MPV_END_FILE_REASON_EOF:   reason = L"eof";  break;
                    case MPV_END_FILE_REASON_STOP:  reason = L"stop"; break;
                    case MPV_END_FILE_REASON_QUIT:  reason = L"quit"; break;
                    case MPV_END_FILE_REASON_ERROR:
                        reason = L"error";
                        error = Utf8ToWide(mpv_error_string(ef->error));
                        break;
                    default: return;  // REDIRECT u otros: no es un fin real
                }
            }
            m_playing = false;
            m_paused = false;
            if (!m_lastTitle.empty()) {
                m_lastTitle.clear();
                Post(L"{\"accion\":\"streamTitle\",\"title\":\"\"}");
            }
            std::wstring j = std::wstring(L"{\"accion\":\"mpvStateChanged\",\"state\":\"stopped\",\"reason\":\"") + reason + L"\"";
            if (!error.empty()) j += L",\"error\":\"" + JsonEscape(error) + L"\"";
            Post(j + L"}");
            break;
        }

        case MPV_EVENT_LOG_MESSAGE: {
            auto* lm = static_cast<mpv_event_log_message*>(ev->data);
            if (lm) {
                std::string line = std::string("[mpv/") + lm->prefix + "] " + lm->text;
                OutputDebugStringA(line.c_str());
            }
            break;
        }

        case MPV_EVENT_PROPERTY_CHANGE: {
            auto* prop = static_cast<mpv_event_property*>(ev->data);
            if (!prop) break;
            const bool has = prop->data != nullptr;

            switch (ev->reply_userdata) {

                case OBS_TIME:
                    if (has && prop->format == MPV_FORMAT_DOUBLE) {
                        m_position = *static_cast<double*>(prop->data);
                        SendPosition(false);
                    }
                    break;

                case OBS_DURATION:
                    // Sin dato (fichero sin duración) → 0, no arrastrar la del anterior
                    m_duration = (has && prop->format == MPV_FORMAT_DOUBLE)
                                     ? *static_cast<double*>(prop->data) : 0.0;
                    break;

                case OBS_PAUSE:
                    if (has && prop->format == MPV_FORMAT_FLAG) {
                        m_paused = *static_cast<int*>(prop->data) != 0;
                        if (m_playing.load()) {   // evita el evento inicial antes de cargar nada
                            Post(State(m_paused.load() ? L"paused" : L"playing"));
                            SendPosition(true);
                        }
                    }
                    break;

                case OBS_EOF:
                    if (has && prop->format == MPV_FORMAT_FLAG &&
                        *static_cast<int*>(prop->data) != 0) {
                        // keep-open=yes no emite END_FILE al terminar: este es el aviso de fin de pista
                        m_playing = false;
                        Post(State(L"ended"));
                    }
                    break;

                case OBS_FILENAME:
                    if (has && prop->format == MPV_FORMAT_STRING) {
                        const char* fn = *static_cast<const char**>(prop->data);
                        if (fn) {
                            Post(L"{\"accion\":\"mpvFileInfo\",\"filename\":\"" +
                                 JsonEscape(Utf8ToWide(fn)) + L"\"}");
                        }
                    }
                    break;

                case OBS_AUDIO_CODEC:
                case OBS_VIDEO_CODEC:
                    if (has && prop->format == MPV_FORMAT_STRING) {
                        const char* name = *static_cast<const char**>(prop->data);
                        if (name) {
                            Post(std::wstring(L"{\"accion\":\"mpvCodec\",\"kind\":\"") +
                                 (ev->reply_userdata == OBS_AUDIO_CODEC ? L"audio" : L"video") +
                                 L"\",\"name\":\"" + JsonEscape(Utf8ToWide(name)) + L"\"}");
                        }
                    }
                    break;

                case OBS_AB_LOOP_A:
                case OBS_AB_LOOP_B:
                    // No hace falta hacer nada especial; mpv gestiona el bucle solo.
                    // Si quisiéramos podríamos avisar a JS de que el loop está activo,
                    // pero la UI ya lo refleja al pulsar el botón.
                    break;

                case OBS_TITLE:
                    if (has && prop->format == MPV_FORMAT_STRING) {
                        const char* raw = *static_cast<char**>(prop->data);
                        if (raw) {
                            const std::wstring titulo = Utf8ToWide(raw);
                            if (titulo != m_lastTitle) {
                                m_lastTitle = titulo;
                                Post(L"{\"accion\":\"streamTitle\",\"title\":\"" +
                                     JsonEscape(titulo) + L"\"}");
                            }
                        }
                    }
                    break;

                case OBS_TRACK_LIST:
                    if (has && prop->format == MPV_FORMAT_NODE) {
                        PostTrackListJson(static_cast<mpv_node*>(prop->data));
                    }
                    break;
            }
            break;
        }

        default:
            break;
    }
}

// ============================================================
// Comandos de reproducción (la API de mpv es thread-safe)
// ============================================================
void MpvBridge::OnDropFiles(HDROP drop) {
    if (!drop) return;
    if (DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0) == 0) return;
    UINT len = DragQueryFileW(drop, 0, nullptr, 0);
    if (len == 0) return;
    std::wstring path(len + 1, L'\0');
    DragQueryFileW(drop, 0, path.data(), len + 1);
    path.resize(len);
    Post(L"{\"accion\":\"archivoSoltado\",\"path\":\"" + JsonEscape(path) + L"\"}");
}

bool MpvBridge::Play(const std::wstring& url) {
    if (!m_mpv) return false;
    std::string utf8 = WideToUtf8(url);
    // "pause" es una propiedad global: si el vídeo anterior quedó en pausa, el nuevo
    // arrancaría pausado aunque la UI muestre ⏸. Se quita la pausa antes de cargar.
    int unpause = 0;
    mpv_set_property(m_mpv, "pause", MPV_FORMAT_FLAG, &unpause);
    const char* cmd[] = {"loadfile", utf8.c_str(), "replace", nullptr};
    return mpv_command(m_mpv, cmd) >= 0;
}

void MpvBridge::Pause() {
    if (!m_mpv) return;
    int v = 1;
    mpv_set_property(m_mpv, "pause", MPV_FORMAT_FLAG, &v);
}

void MpvBridge::Resume() {
    if (!m_mpv) return;
    int v = 0;
    mpv_set_property(m_mpv, "pause", MPV_FORMAT_FLAG, &v);
}

void MpvBridge::TogglePause() {
    if (!m_mpv) return;
    int v = m_paused.load() ? 0 : 1;
    mpv_set_property(m_mpv, "pause", MPV_FORMAT_FLAG, &v);
}

void MpvBridge::Stop() {
    if (!m_mpv) return;
    const char* cmd[] = {"stop", nullptr};
    mpv_command(m_mpv, cmd);
}

void MpvBridge::Seek(double seconds) {
    if (!m_mpv) return;
    if (seconds < 0.0) seconds = 0.0;
    // Asignar time-pos = seek absoluto, sin formatear el número a texto
    // (std::to_string depende de la configuración regional: "12,5" rompería el comando)
    mpv_set_property(m_mpv, "time-pos", MPV_FORMAT_DOUBLE, &seconds);
}

void MpvBridge::SetVolume(double volume) {
    if (!m_mpv) return;
    if (volume < 0.0) volume = 0.0;
    if (volume > 1.0) volume = 1.0;
    double v = volume * 100.0;  // mpv usa 0-100
    mpv_set_property(m_mpv, "volume", MPV_FORMAT_DOUBLE, &v);
}

// ============================================================
// Control avanzado
// ============================================================
void MpvBridge::SkipSeconds(double sec) {
    if (!m_mpv) return;
    // "seek <sec> relative" — positivo adelanta, negativo retrocede
    std::string s = std::to_string(sec);
    const char* cmd[] = {"seek", s.c_str(), "relative", nullptr};
    mpv_command(m_mpv, cmd);
}

void MpvBridge::SetSpeed(double speed) {
    if (!m_mpv) return;
    if (speed < 0.1) speed = 0.1;
    if (speed > 4.0) speed = 4.0;
    mpv_set_property(m_mpv, "speed", MPV_FORMAT_DOUBLE, &speed);
}

void MpvBridge::TakeScreenshot(const std::wstring& outputDir) {
    if (!m_mpv) {
        OutputDebugStringW(L"[mpv] TakeScreenshot SIN m_mpv\n");
        return;
    }

    // Genera nombre: CatsMediaplayer_YYYYMMDD_HHMMSS.png
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t fname[128];
    swprintf(fname, 128, L"CatsMediaplayer_%04d%02d%02d_%02d%02d%02d.png",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    std::wstring fullPath = outputDir;
    if (!fullPath.empty() && fullPath.back() != L'\\' && fullPath.back() != L'/')
        fullPath += L'\\';
    fullPath += fname;

    // mpv quiere forward slashes
    std::wstring mpvPath = fullPath;
    for (auto& c : mpvPath) if (c == L'\\') c = L'/';

    std::string path = WideToUtf8(mpvPath);
    OutputDebugStringW((L"[mpv] TakeScreenshot -> " + mpvPath + L"\n").c_str());

    // mpv espera el comando como array de strings terminados en nullptr
    // "screenshot-to-file <path> <mode>"
    const char* cmd[] = {"screenshot-to-file", path.c_str(), "video", nullptr};
    int ret = mpv_command(m_mpv, cmd);

    OutputDebugStringW((L"[mpv] screenshot-to-file ret=" +
                        std::to_wstring(ret) + L"\n").c_str());

    std::wstring result;
    if (ret >= 0) {
        result = L"{\"accion\":\"mpvSnapshot\",\"ok\":true,\"path\":\"" + JsonEscape(fullPath) + L"\"}";
    } else {
        std::wstring err = Utf8ToWide(mpv_error_string(ret));
        result = L"{\"accion\":\"mpvSnapshot\",\"ok\":false,\"error\":\"" + JsonEscape(err) + L"\"}";
    }
    Post(result);
}

void MpvBridge::LoadSubtitle(const std::wstring& filePath) {
    if (!m_mpv) return;
    std::string path = WideToUtf8(filePath);
    const char* cmd[] = {"sub-add", path.c_str(), "select", nullptr};
    mpv_command(m_mpv, cmd);
}

void MpvBridge::SetABLoop(double a, double b) {
    if (!m_mpv) return;
    if (a < 0.0) a = 0.0;
    if (b <= a) return;
    mpv_set_property(m_mpv, "ab-loop-a", MPV_FORMAT_DOUBLE, &a);
    mpv_set_property(m_mpv, "ab-loop-b", MPV_FORMAT_DOUBLE, &b);
}

void MpvBridge::ClearABLoop() {
    if (!m_mpv) return;
    // mpv acepta "no" (string) para desactivar
    mpv_set_property_string(m_mpv, "ab-loop-a", "no");
    mpv_set_property_string(m_mpv, "ab-loop-b", "no");
}

void MpvBridge::SetAudioTrack(int id) {
    if (!m_mpv) return;
    if (id < 0)         mpv_set_property_string(m_mpv, "aid", "auto");
    else if (id == 0)   mpv_set_property_string(m_mpv, "aid", "no");
    else {
        int64_t v = id;
        mpv_set_property(m_mpv, "aid", MPV_FORMAT_INT64, &v);
    }
}

void MpvBridge::SetSubtitleTrack(int id) {
    if (!m_mpv) return;
    if (id < 0)         mpv_set_property_string(m_mpv, "sid", "auto");
    else if (id == 0)   mpv_set_property_string(m_mpv, "sid", "no");
    else {
        int64_t v = id;
        mpv_set_property(m_mpv, "sid", MPV_FORMAT_INT64, &v);
    }
}

// ============================================================
// Superficie de vídeo (solo hilo de UI)
// ============================================================
void MpvBridge::ShowSurface() {
    if (!m_hwndVideo) return;
    SetWindowPos(m_hwndVideo, HWND_TOP,
                 m_bounds[0], m_bounds[1], m_bounds[2], m_bounds[3],
                 SWP_SHOWWINDOW | SWP_NOACTIVATE);
    m_visible = true;
}

void MpvBridge::HideSurface() {
    if (!m_hwndVideo) return;
    ShowWindow(m_hwndVideo, SW_HIDE);
    m_visible = false;
}

void MpvBridge::SetSurfaceBounds(int x, int y, int w, int h) {
    // Guardar siempre por si ShowSurface() lo necesita después
    m_bounds[0] = x; m_bounds[1] = y; m_bounds[2] = w; m_bounds[3] = h;

    if (!m_hwndVideo || !m_visible) return;

    // Si no cambia, salir (evita SetWindowPos innecesario y parpadeo residual)
    RECT rc;
    GetWindowRect(m_hwndVideo, &rc);
    HWND parent = GetParent(m_hwndVideo);
    POINT tl = { rc.left, rc.top };
    if (parent) ScreenToClient(parent, &tl);
    int curW = rc.right  - rc.left;
    int curH = rc.bottom - rc.top;

    if (tl.x == x && tl.y == y && curW == w && curH == h) return;

    // HDWP: mueve + redimensiona + redibuja en UNA sola operación atómica.
    // Sin esto, Windows procesa el movimiento y el resize por separado,
    // y se ven uno o dos frames con el tamaño/posición antiguos.
    HDWP hdwp = BeginDeferWindowPos(1);
    if (hdwp) {
        hdwp = DeferWindowPos(hdwp, m_hwndVideo, nullptr,
                              x, y, w, h,
                              SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        if (hdwp) {
            EndDeferWindowPos(hdwp);
            return;
        }
    }
    // Fallback si BeginDeferWindowPos falla
    SetWindowPos(m_hwndVideo, nullptr, x, y, w, h,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
}

// ============================================================
// Audio
// ============================================================
void MpvBridge::SetAudioExclusive(bool exclusive) {
    if (!m_mpv) return;
    mpv_set_property_string(m_mpv, "audio-exclusive", exclusive ? "yes" : "no");
}

void MpvBridge::SetAudioDevice(const std::wstring& deviceId) {
    if (!m_mpv) return;
    std::string dev;
    if (deviceId.empty() || deviceId == L"default" || deviceId == L"auto") {
        dev = "auto";
    } else {
        dev = WideToUtf8(deviceId);
        // mpv nombra los dispositivos WASAPI como "wasapi/<id del endpoint>"
        if (dev.rfind("wasapi/", 0) != 0) dev = "wasapi/" + dev;
    }
    mpv_set_property_string(m_mpv, "audio-device", dev.c_str());
}

// ============================================================
// Filtros y subtítulos
// ============================================================
// Ajustes manuales (brillo/contraste/saturación) + presets TV
// 1) Color con propiedades nativas de mpv (GPU, no afecta a hwdec)
// 2) Efectos de imagen (scanlines, VHS, glow) con filtros lavfi
void MpvBridge::SetVideoFilters(double brightness, double contrast, double saturation,
                                 const std::wstring& preset) {
    if (!m_mpv) return;

    // ============================================================
    // 1) Propiedades nativas
    // ============================================================
    // Escala natural (slider CSS: 100% = normal):
    //   b, gamma, hue: -1..1 (0 normal)    c, s: multiplicador (1 normal)
    double b = (brightness - 100.0) / 100.0;
    double c = contrast / 100.0;
    double s = saturation / 100.0;
    double gamma = 0.0;
    double hue   = 0.0;

    if (preset == L"crt") {
        b += 0.05; c *= 1.05; s *= 1.15; gamma += 0.10;
    } else if (preset == L"plasma") {
        b += 0.06; c *= 1.15; s *= 1.35;
    } else if (preset == L"vhs") {
        b += 0.03; c *= 1.10; s *= 1.50; gamma += 0.15; hue += 0.05;
    } else if (preset == L"lcd") {
        b -= 0.05; c *= 1.15; s *= 0.90; gamma -= 0.10;
    }

    // Las propiedades de mpv van de -100 a 100 con 0 = normal
    auto aMpv = [](double v) { return std::fmax(-100.0, std::fmin(100.0, v)); };
    double mb = aMpv(b * 100.0);
    double mc = aMpv((c - 1.0) * 100.0);
    double ms = aMpv((s - 1.0) * 100.0);
    double mg = aMpv(gamma * 100.0);
    double mh = aMpv(hue * 100.0);

    mpv_set_property(m_mpv, "brightness", MPV_FORMAT_DOUBLE, &mb);
    mpv_set_property(m_mpv, "contrast",   MPV_FORMAT_DOUBLE, &mc);
    mpv_set_property(m_mpv, "saturation", MPV_FORMAT_DOUBLE, &ms);
    mpv_set_property(m_mpv, "gamma",      MPV_FORMAT_DOUBLE, &mg);
    mpv_set_property(m_mpv, "hue",        MPV_FORMAT_DOUBLE, &mh);

    // ============================================================
    // 2) Efectos lavfi (solo para CRT, VHS, Plasma)
    // ============================================================
    //
    // Los filtros se combinan con comas, se aplican en orden.
    // Orden típico: aberración → ruido → líneas → blur/bloom → viñeta.
    // Todo va dentro de lavfi=[...] para que mpv lo pase tal cual a libavfilter.
    //
    std::string vf;

    if (preset == L"crt") {
        // CRT de tubo:
        //   - líneas de escaneo visibles (1 de cada 2 px)
        //   - bloom suave (gblur pequeño) para el halo del fósforo
        //   - viñeta marcada en las esquinas
        //   - unsharp para realzar el borde de las líneas
        vf = "lavfi=[drawgrid=w=iw:h=2:t=1:c=black@0.55"
             ",gblur=sigma=0.35:steps=1"
             ",vignette=PI/4"
             ",unsharp=3:3:0.5:3:3:0.0]";
    } else if (preset == L"vhs") {
        // VHS analógico:
        //   - aberración cromática fuerte (rojo/azul desplazados)
        //   - ruido temporal (parpadea frame a frame)
        //   - ligero blur (como la cinta)
        //   - viñeta
        vf = "lavfi=[chromashift=crh=6:cbh=-6"
             ",noise=alls=18:allf=t+u"
             ",gblur=sigma=0.6:steps=1"
             ",vignette=PI/5]";
    } else if (preset == L"plasma") {
        // Plasma: glow más marcado y colores brillantes
        vf = "lavfi=[gblur=sigma=0.8:steps=1"
             ",unsharp=5:5:0.6:5:5:0.0"
             ",vignette=PI/6]";
    }
    // "lcd" y "ninguno" no añaden efectos lavfi (vf vacío = sin filtros)

    mpv_set_property_string(m_mpv, "vf", vf.c_str());

    char buf[512];
    snprintf(buf, sizeof(buf),
             "[vf] preset=%ls b=%.1f c=%.1f s=%.1f g=%.1f h=%.1f vf='%s'\n",
             preset.c_str(), mb, mc, ms, mg, mh, vf.c_str());
    OutputDebugStringA(buf);
}

// Aplica la cadena de filtros de audio ya construida por la UI (EQ de 10 bandas + preamp),
// p. ej. "lavfi=[volume=-2dB,equalizer=f=31:t=o:w=1:g=5,...]". Cadena vacía = sin filtros.
// Se pasa tal cual a mpv: no añadir comillas ni escapes.
void MpvBridge::SetAudioFilter(const std::wstring& af) {
    if (!m_mpv) return;
    const std::string afStr = WideToUtf8(af);
    int rc = mpv_set_property_string(m_mpv, "af", afStr.c_str());
    if (rc < 0) {
        std::string msg = "[af] mpv rechazó el filtro (" + std::string(mpv_error_string(rc)) +
                          "): " + afStr + "\n";
        OutputDebugStringA(msg.c_str());
    }
}

void MpvBridge::SetSubConfig(double delay, int scale, int pos) {
    if (!m_mpv) return;
    mpv_set_property(m_mpv, "sub-delay", MPV_FORMAT_DOUBLE, &delay);
    double s = scale / 100.0;
    mpv_set_property(m_mpv, "sub-scale", MPV_FORMAT_DOUBLE, &s);
    double p = pos;
    mpv_set_property(m_mpv, "sub-pos", MPV_FORMAT_DOUBLE, &p);
}

// ============================================================
// Configuración de vídeo (secciones de Ajustes)
// ============================================================
void MpvBridge::ApplyVideoConfig(const VideoConfig& cfg) {
    if (!m_mpv) return;

    auto setStr = [this](const char* k, const std::string& v) {
        mpv_set_property_string(m_mpv, k, v.c_str());
    };
    auto setFlag = [this](const char* k, bool v) {
        int i = v ? 1 : 0;
        mpv_set_property(m_mpv, k, MPV_FORMAT_FLAG, &i);
    };

    // Aceleración
    setStr("hwdec", cfg.hwdec);

    // Calidad de imagen
    setStr("scale", cfg.scale);
    setStr("dscale", cfg.scale);
    setStr("cscale", cfg.scale);
    setStr("tone-mapping", cfg.toneMapping);
    setFlag("deband", cfg.deband);

    // Interpolación (motion smoothing)
    setStr("video-sync", cfg.interpolation ? "display-resample" : cfg.videoSync);
    setStr("interpolation", cfg.interpolation ? "yes" : "no");
    setStr("tscale", cfg.interpolation ? "oversample" : "linear");

    // Subtítulos
    setStr("sub-auto", cfg.subAuto);

    // Audio: preservar tono al cambiar velocidad
    setFlag("audio-pitch-correction", cfg.preservePitch);

    std::string log = "[main] VideoConfig aplicada: hwdec=" + cfg.hwdec +
                      " scale=" + cfg.scale +
                      " tone=" + cfg.toneMapping +
                      " sync=" + cfg.videoSync +
                      " deband=" + (cfg.deband ? "1" : "0") +
                      " interp=" + (cfg.interpolation ? "1" : "0") +
                      "\n";
    OutputDebugStringA(log.c_str());
}
