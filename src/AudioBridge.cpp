#include "AudioBridge.h"
#include <sstream>
#include <fstream>
#include <cstdint>
#include <iomanip>   // std::setprecision
#include <vector>
#include <locale>
#include <regex>
#include <thread>
#include <chrono>
#include <algorithm>
#include <shlobj.h>
#include <shobjidl.h>
#include <combaseapi.h>
#include "LibraryScanner.h"

#include <taglib/taglib.h>
#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/tpropertymap.h>
#include <taglib/attachedpictureframe.h>
#include <taglib/textidentificationframe.h>
#include <taglib/id3v2tag.h>
#include <taglib/mpegfile.h>
#include <taglib/flacfile.h>
#include <taglib/flacpicture.h>
#include <taglib/xiphcomment.h>
#include <taglib/mp4file.h>
#include <taglib/mp4tag.h>
#include <taglib/mp4item.h>
#include <taglib/mp4coverart.h>

// ============================================================
// Parser JSON
// ============================================================
std::wstring AudioBridge::GetJsonString(const std::wstring& json, const std::wstring& key) {
    // Captura el contenido del valor, incluyendo escapes
    std::wstring pattern = L"\"" + key + L"\"\\s*:\\s*\"((?:[^\"\\\\]|\\\\.)*)\"";
    std::wregex re(pattern);
    std::wsmatch m;
    if (std::regex_search(json, m, re) && m.size() > 1) {
        std::wstring val = m[1].str();
        // Des-escapa \\ \/ \" \n \r \t y \uXXXX
        std::wstring out;
        out.reserve(val.size());
        for (size_t i = 0; i < val.size(); ++i) {
            if (val[i] == L'\\' && i + 1 < val.size()) {
                wchar_t c = val[i + 1];
                if (c == L'"')  { out += L'"';  i++; continue; }
                if (c == L'\\') { out += L'\\'; i++; continue; }
                if (c == L'/')  { out += L'/';  i++; continue; }
                if (c == L'n')  { out += L'\n'; i++; continue; }
                if (c == L'r')  { out += L'\r'; i++; continue; }
                if (c == L't')  { out += L'\t'; i++; continue; }
                if (c == L'u' && i + 5 < val.size()) {
                    // \uXXXX — no lo usamos pero por completitud
                    out += L'?';
                    i += 5;
                    continue;
                }
            }
            out += val[i];
        }
        return out;
    }
    return L"";
}

int AudioBridge::GetJsonInt(const std::wstring& json, const std::wstring& key, int def) {
    std::wstring pattern = L"\"" + key + L"\"\\s*:\\s*(-?\\d+)";
    std::wregex re(pattern);
    std::wsmatch m;
    if (std::regex_search(json, m, re) && m.size() > 1) return std::stoi(m[1].str());
    return def;
}

bool AudioBridge::GetJsonBool(const std::wstring& json, const std::wstring& key, bool def) {
    std::wstring pattern = L"\"" + key + L"\"\\s*:\\s*(true|false)";
    std::wregex re(pattern);
    std::wsmatch m;
    if (std::regex_search(json, m, re) && m.size() > 1) return m[1].str() == L"true";
    return def;
}

double AudioBridge::GetJsonDouble(const std::wstring& json, const std::wstring& key, double def) {
    std::wstring pattern = L"\"" + key + L"\"\\s*:\\s*(-?[0-9]*\\.?[0-9]+)";
    std::wregex re(pattern);
    std::wsmatch m;
    if (std::regex_search(json, m, re) && m.size() > 1) {
        return std::wcstod(m[1].str().c_str(), nullptr);
    }
    return def;
}

// ============================================================
// Constructor / Destructor
// ============================================================
AudioBridge::AudioBridge() = default;
AudioBridge::~AudioBridge() {
    StopStatusTimer();   // antes de tocar el motor
    ResetAudioSafe();
}

void AudioBridge::Initialize(SendToWebViewFn sendFn) {
    m_send = std::move(sendFn);

    // Conectar el análisis de espectro del motor al WebView
    SendToWebViewFn sender = m_send;
    m_engine.SetSpectrumCallback([sender](const std::vector<float>& bands) {
        if (!sender) return;
        std::wstringstream ss;
        ss << std::fixed << std::setprecision(3);
        ss << L"{\"accion\":\"audioSpectrum\",\"bands\":[";
        for (size_t i = 0; i < bands.size(); ++i) {
            if (i > 0) ss << L",";
            ss << bands[i];
        }
        ss << L"]}";
        sender(ss.str());
    });

    // WASAPI perdió el dispositivo (auriculares desconectados, endpoint inválido):
    // avisar a la UI para que no siga enseñando "reproduciendo" sin sonido.
    m_engine.SetStreamLostCallback([sender]() {
        if (sender) sender(L"{\"accion\":\"audioDeviceLost\"}");
    });

    StartStatusTimer();
}

// ============================================================
// Dispatcher
// ============================================================
void AudioBridge::HandleMessage(const std::wstring& json) {
    std::wstring accion = GetJsonString(json, L"accion");
    if (accion.empty()) return;

    if (accion == L"configAudio")                   HandleConfigAudio(json);
    else if (accion == L"listarDispositivosAudio")  HandleListarDispositivos(json);
    else if (accion == L"testTone")                 HandleTestTone(json);
    else if (accion == L"audioStop")                HandleStop(json);
    else if (accion == L"audioSetVolume")           HandleSetVolume(json);
    else if (accion == L"setAudioEq")               HandleSetAudioEq(json);
    else if (accion == L"audioGetStatus")           HandleGetStatus(json);
    else if (accion == L"audioOpenFile")            HandleOpenFile(json);
    else if (accion == L"audioPause")               HandlePause(json);
    else if (accion == L"audioResume")              HandleResume(json);
    else if (accion == L"audioSeek")                HandleSeek(json);
    else if (accion == L"saveTrackTags")            HandleSaveTrackTags(json);
    else if (accion == L"abrirCarpetaBiblioteca")   HandleAbrirCarpetaBiblioteca(json);
    else if (accion == L"abrirArchivosBiblioteca")  HandleAbrirArchivosBiblioteca(json);
    else if (accion == L"escanearCarpeta")          HandleEscanearCarpeta(json);
    else if (accion == L"abrirCarpetaVideos")       HandleAbrirCarpetaVideos(json);
    else if (accion == L"escanearCarpetaVideos")    HandleEscanearCarpetaVideos(json);
    else if (accion == L"startVideoTransfer")       HandleStartVideoTransfer(json);
    else if (accion == L"videoChunk")               HandleVideoChunk(json);
    else if (accion == L"endVideoTransfer")         HandleEndVideoTransfer(json);
}

// ============================================================
// configAudio
// ============================================================
void AudioBridge::HandleConfigAudio(const std::wstring& json) {
    AudioConfig cfg;

    std::wstring mode = GetJsonString(json, L"mode");
    if (mode == L"wasapi-exclusive") cfg.mode = OutputMode::WasapiExclusive;
    else if (mode == L"asio")        cfg.mode = OutputMode::Asio;
    else if (mode == L"directsound") cfg.mode = OutputMode::DirectSound;
    else                             cfg.mode = OutputMode::WasapiShared;

    cfg.deviceId    = GetJsonString(json, L"device");
    cfg.sampleRate  = GetJsonInt(json, L"sampleRate", 48000);
    cfg.bitDepth    = GetJsonInt(json, L"bitDepth", 24);
    cfg.bufferPreset = GetJsonInt(json, L"bufferPreset", 2);
    cfg.bitPerfect  = GetJsonBool(json, L"bitPerfect", false);
    cfg.exclusive   = GetJsonBool(json, L"exclusive", false);

    if (cfg.mode == OutputMode::Asio || cfg.mode == OutputMode::DirectSound) {
        cfg.mode = OutputMode::WasapiShared;
    }

    // Si hay un ApplyConfig anterior aún corriendo, esperar a que termine.
    // De esta forma no apilamos threads y evitamos race sobre m_engine.
    if (m_configThread.joinable()) {
        m_configThread.join();
    }

    SendToWebViewFn sender = m_send;
    AudioEngine* engine = &m_engine;

    m_configThread = std::thread([engine, cfg, sender]() {
        // ApplyConfig crea objetos COM (MMDeviceEnumerator, IAudioClient) en ESTE hilo,
        // así que necesita su propio apartamento. Sin esto, CoCreateInstance devuelve
        // CO_E_NOTINITIALIZED o, peor, se reutilizan objetos de otro apartamento.
        const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        try {
            AudioConfigResult res = engine->ApplyConfig(cfg);

            std::wstringstream ss;
            ss << L"{";
            ss << L"\"accion\":\"audioConfigApplied\",";
            ss << L"\"ok\":" << (res.ok ? L"true" : L"false") << L",";
            ss << L"\"sampleRate\":" << res.sampleRate << L",";
            ss << L"\"bitDepth\":" << res.bitDepth << L",";
            ss << L"\"channels\":" << res.channels << L",";
            ss << L"\"deviceName\":\"" << EscapeJsonW(res.deviceName) << L"\",";
            ss << L"\"deviceId\":\"" << EscapeJsonW(res.deviceId) << L"\",";
            ss << L"\"mode\":\"" << EscapeJsonW(res.mode) << L"\",";
            ss << L"\"bitPerfect\":" << (res.bitPerfect ? L"true" : L"false");
            if (!res.ok) ss << L",\"error\":\"" << EscapeJsonW(res.error) << L"\"";
            ss << L"}";

            if (sender) sender(ss.str());
        } catch (...) {
            if (sender) {
                sender(L"{\"accion\":\"audioConfigApplied\",\"ok\":false,\"error\":\"Excepcion al aplicar\"}");
            }
        }
        if (SUCCEEDED(hrCo)) CoUninitialize();   // solo si ESTA llamada inicializó COM
    });
}

void AudioBridge::HandleListarDispositivos(const std::wstring&) {
    auto devices = AudioEngine::EnumerateDevices();

    std::wstringstream ss;
    ss << L"{\"accion\":\"listaDispositivos\",\"dispositivos\":[";
    for (size_t i = 0; i < devices.size(); ++i) {
        const auto& d = devices[i];
        if (i > 0) ss << L",";
        ss << L"{";
        ss << L"\"id\":\"" << d.id << L"\",";
        ss << L"\"nombre\":\"" << d.name << L"\",";
        ss << L"\"esDefault\":" << (d.isDefault ? L"true" : L"false");
        ss << L"}";
    }
    ss << L"]}";

    if (m_send) m_send(ss.str());
}

void AudioBridge::HandleTestTone(const std::wstring& json) {
    int freq = GetJsonInt(json, L"frequency", 440);
    int dur  = GetJsonInt(json, L"duration", 3);
    m_engine.PlayTestTone((float)freq, (float)dur);
}

void AudioBridge::HandleStop(const std::wstring&) {
    if (m_player) m_player->Stop();
    m_engine.Stop();
    EnviarEstado();
}

void AudioBridge::HandleSetVolume(const std::wstring& json) {
    double v = GetJsonDouble(json, L"volume", 1.0);
    m_lastVolume.store((float)v);
    m_engine.SetVolume((float)v);
}

// ============================================================
// setAudioEq: { enabled, preamp, gains:[10 dB], af:"lavfi=[...]" }
// Aquí solo se aplica al motor nativo (WASAPI). El campo 'af' es la cadena
// ya construida por la UI para mpv (vídeo / audio nativo de mpv) y no se usa aquí.
// ============================================================
static std::vector<float> ParseJsonNumberArray(const std::wstring& json, const std::wstring& key) {
    std::vector<float> out;
    std::wregex re(L"\"" + key + L"\"\\s*:\\s*\\[([^\\]]*)\\]");
    std::wsmatch m;
    if (!std::regex_search(json, m, re) || m.size() < 2) return out;

    const std::wstring body = m[1].str();
    size_t pos = 0;
    while (pos <= body.size()) {
        size_t comma = body.find(L',', pos);
        if (comma == std::wstring::npos) comma = body.size();
        std::wistringstream iss(body.substr(pos, comma - pos));
        iss.imbue(std::locale::classic());      // '.' siempre como decimal
        double v;
        if (iss >> v) out.push_back((float)v);
        pos = comma + 1;
    }
    return out;
}

void AudioBridge::HandleSetAudioEq(const std::wstring& json) {
    const bool  enabled = GetJsonBool(json, L"enabled", false);
    const float preamp  = (float)GetJsonDouble(json, L"preamp", 0.0);

    std::vector<float> gains = ParseJsonNumberArray(json, L"gains");
    if (gains.empty()) {                         // compatibilidad: g0..g9 sueltos
        gains.assign(10, 0.0f);
        for (int i = 0; i < 10; ++i)
            gains[i] = (float)GetJsonDouble(json, L"g" + std::to_wstring(i), 0.0);
    }

    m_engine.SetEQ(enabled, gains, preamp);
}

void AudioBridge::HandleGetStatus(const std::wstring&) {
    EnviarEstado();
}

// ============================================================
// Enviar estado actual del motor al WebView
// ============================================================
void AudioBridge::EnviarEstado() {
    if (!m_send) return;

    std::wstringstream ss;
    ss << L"{";
    ss << L"\"accion\":\"audioEstado\",";
    ss << L"\"state\":\"" << (m_engine.IsRunning() ? L"playing" : L"stopped") << L"\",";
    ss << L"\"posicion\":0,";      // Fase B: posición real (de momento llega por audioPosition)
    ss << L"\"duracion\":0,";      // Fase B: duración real del archivo
    ss << L"\"volume\":" << m_lastVolume.load();
    ss << L"}";

    m_send(ss.str());
}

// ============================================================
// Thread que envía estado cada 100 ms
// ============================================================
void AudioBridge::StartStatusTimer() {
    if (m_statusRunning.load()) return;
    m_statusRunning.store(true);
    m_statusThread = std::thread([this]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        int ticks = 0;
        while (m_statusRunning.load()) {
            EnviarEstado();
            // Cada ~2 s comprobamos si el dispositivo predeterminado cambió.
            // Enumerar es caro para hacerlo cada 100 ms.
            if (++ticks >= 20) {
                ticks = 0;
                VigilarDispositivo();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        CoUninitialize();
    });
}

// ============================================================
// Cambio de dispositivo de audio en caliente
// Conectar unos auriculares cambia el endpoint predeterminado, pero el stream
// actual sigue vivo en el viejo (que puede seguir existiendo), así que WASAPI
// no da error. Sin esto, había que reiniciar la app para oír por el nuevo.
// ============================================================
void AudioBridge::VigilarDispositivo() {
    if (!m_engine.IsRunning()) return;

    const std::wstring actual = AudioEngine::DefaultDeviceId();
    if (actual.empty()) return;

    if (m_lastDefaultDeviceId.empty()) {
        m_lastDefaultDeviceId = actual;
        return;
    }
    if (actual == m_lastDefaultDeviceId) return;

    m_lastDefaultDeviceId = actual;
    OutputDebugStringW(L"[AudioBridge] Dispositivo de audio predeterminado cambiado\n");

    if (m_send) m_send(L"{\"accion\":\"audioDevicesChanged\"}");

    // Si el usuario fijó un dispositivo concreto, no migramos: lo respetamos.
    AudioConfig cfg = m_engine.GetConfig();
    if (!cfg.deviceId.empty()) return;

    AudioEngine* engine = &m_engine;
    SendToWebViewFn sender = m_send;
    std::thread([engine, cfg, sender]() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const AudioConfigResult res = engine->ApplyConfig(cfg);
        if (sender) {
            // Mismo mensaje que HandleConfigAudio: la UI ya sabe interpretarlo
            // y muestra el nombre del dispositivo nuevo.
            std::wstringstream ss;
            ss << L"{";
            ss << L"\"accion\":\"audioConfigApplied\",";
            ss << L"\"ok\":" << (res.ok ? L"true" : L"false") << L",";
            ss << L"\"sampleRate\":" << res.sampleRate << L",";
            ss << L"\"bitDepth\":" << res.bitDepth << L",";
            ss << L"\"channels\":" << res.channels << L",";
            ss << L"\"deviceName\":\"" << EscapeJsonW(res.deviceName) << L"\",";
            ss << L"\"deviceId\":\"" << EscapeJsonW(res.deviceId) << L"\",";
            ss << L"\"mode\":\"" << EscapeJsonW(res.mode) << L"\",";
            ss << L"\"bitPerfect\":" << (res.bitPerfect ? L"true" : L"false");
            if (!res.ok) ss << L",\"error\":\"" << EscapeJsonW(res.error) << L"\"";
            ss << L"}";
            sender(ss.str());
        }
        if (SUCCEEDED(hr)) CoUninitialize();
    }).detach();
}

void AudioBridge::StopStatusTimer() {
    m_statusRunning.store(false);
    if (m_statusThread.joinable()) m_statusThread.join();
}

// ============================================================
// Wrapper SEH — SIN objetos locales dentro de __try/__except
// ============================================================
// Solo el __try/__except: sin std::wstring ni otros objetos con destructor.
// Devuelve 1 = OK, 0 = fallo normal, -1 = excepción SEH.
static int SehPlayFile(AudioPlayer* player, const std::wstring& path, std::string& err) {
    int result = 0;
    __try {
        result = player->PlayFile(path, err) ? 1 : 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        result = -1;
    }
    return result;
}

static bool SafePlayFile(AudioPlayer* player, const std::wstring& path, std::string& err) {
    int r = SehPlayFile(player, path, err);
    if (r == 1) return true;
    if (r < 0) {
        err = "Excepcion al decodificar (archivo corrupto?)";
        std::wstring msg = L"[AudioBridge] EXCEPCION PlayFile: ";
        msg += path;
        msg += L"\n";
        OutputDebugStringW(msg.c_str());
    } else {
        std::wstring msg = L"[AudioBridge] FALLO PlayFile: ";
        msg += path;
        msg += L"\n";
        OutputDebugStringW(msg.c_str());
    }
    return false;
}

// ============================================================
// Reproducción de archivos de audio
// ============================================================
void AudioBridge::HandleOpenFile(const std::wstring& json) {
    std::wstring path = GetJsonString(json, L"filePath");
    if (path.empty()) {
        OutputDebugStringW(L"[AudioBridge] audioOpenFile SIN PATH\n");
        return;
    }

    OutputDebugStringW((L"[AudioBridge] audioOpenFile: " + path + L"\n").c_str());

    // Comprobar que el archivo existe antes de pasarlo a FFmpeg
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        OutputDebugStringW((L"[AudioBridge] ⚠ Archivo NO existe: " + path + L"\n").c_str());
        std::wstringstream ss;
        ss << L"{\"accion\":\"audioFileOpened\",\"ok\":false,\"error\":\"Archivo no encontrado\"}";
        if (m_send) m_send(ss.str());
        return;
    }

    OutputDebugStringW(L"[AudioBridge] 1) Comprobando player...\n");

    if (!m_player) {
        OutputDebugStringW(L"[AudioBridge] 1a) Creando AudioPlayer\n");
        m_player = std::make_unique<AudioPlayer>(&m_engine);
        SendToWebViewFn sender = m_send;
        m_player->SetPositionCallback([sender](double pos, double dur, const std::string& state) {
            if (!sender) return;
            std::wstringstream ss;
            ss << L"{\"accion\":\"audioPosition\",";
            ss << L"\"pos\":" << pos << L",";
            ss << L"\"dur\":" << dur << L",";
            std::wstring wstate(state.begin(), state.end());
            ss << L"\"state\":\"" << wstate << L"\"}";
            sender(ss.str());
        });
    }
    OutputDebugStringW(L"[AudioBridge] 1b) Player OK\n");

    OutputDebugStringW(L"[AudioBridge] 2) Comprobando engine...\n");
    if (!m_engine.IsRunning()) {
        OutputDebugStringW(L"[AudioBridge] 2a) Aplicando config WASAPI\n");
        AudioConfig cfg;
        cfg.mode = OutputMode::WasapiShared;
        cfg.sampleRate = 48000;
        cfg.bitDepth = 24;
        cfg.bufferPreset = 2;
        m_engine.ApplyConfig(cfg);
    }
    OutputDebugStringW(L"[AudioBridge] 2b) Engine OK\n");

    OutputDebugStringW(L"[AudioBridge] 3) Llamando PlayFile...\n");
    std::string err;
    bool ok = SafePlayFile(m_player.get(), path, err);
    OutputDebugStringW((L"[AudioBridge] 3b) PlayFile devolvió: " + std::to_wstring(ok ? 1 : 0) + L"\n").c_str());

    OutputDebugStringW(L"[AudioBridge] 4) Enviando respuesta a JS...\n");
    std::wstringstream ss;
    ss << L"{\"accion\":\"audioFileOpened\",";
    ss << L"\"ok\":" << (ok ? L"true" : L"false");
    if (!ok) {
        std::wstring werr(err.begin(), err.end());
        ss << L",\"error\":\"" << EscapeJsonW(werr) << L"\"";
    } else {
        MediaInfo info = m_player->LastInfo();
        ss << L",\"duration\":"   << info.durationSec;
        ss << L",\"sampleRate\":" << info.sampleRate;
        ss << L",\"channels\":"   << info.channels;
        ss << L",\"bitDepth\":"   << info.bitDepth;
        ss << L",\"bitrate\":"    << info.bitrate;
        std::wstring codec(info.codecName.begin(), info.codecName.end());
        ss << L",\"codec\":\"" << EscapeJsonW(codec) << L"\"";
        std::wstring container(info.formatName.begin(), info.formatName.end());
        ss << L",\"container\":\"" << EscapeJsonW(container) << L"\"";
    }
    ss << L"}";
    if (m_send) {
        m_send(ss.str());
        OutputDebugStringW(L"[AudioBridge] 4b) Respuesta enviada\n");
    } else {
        OutputDebugStringW(L"[AudioBridge] 4b) ⚠ m_send es null\n");
    }
}

void AudioBridge::HandlePause(const std::wstring&) {
    if (m_player) m_player->Pause();
    EnviarEstado();
}

void AudioBridge::HandleResume(const std::wstring&) {
    if (m_player) m_player->Resume();
    EnviarEstado();
}

void AudioBridge::HandleSeek(const std::wstring& json) {
    double sec = GetJsonDouble(json, L"seconds", 0.0);
    if (m_player) m_player->Seek(sec);
}

// ============================================================
// Escapado JSON
// ============================================================
std::wstring AudioBridge::EscapeJsonW(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 16);
    for (wchar_t c : s) {
        switch (c) {
            case L'"':  out += L"\\\""; break;
            case L'\\': out += L"\\\\"; break;
            case L'\n': out += L"\\n"; break;
            case L'\r': out += L"\\r"; break;
            case L'\t': out += L"\\t"; break;
            default:
                if (c < 0x20) {
                    wchar_t buf[8];
                    swprintf_s(buf, L"\\u%04X", (unsigned)c);
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

std::wstring AudioBridge::EscapeJsonA(const std::string& s) {
    if (s.empty()) return {};
    // Convertir UTF-8 → UTF-16 correctamente
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(),
                                nullptr, 0);
    if (n <= 0) {
        // Fallback: tratar como ASCII (por si el string no es UTF-8 válido)
        std::wstring w(s.begin(), s.end());
        return EscapeJsonW(w);
    }
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(),
                        w.data(), n);
    return EscapeJsonW(w);
}

// ============================================================
// Diálogos nativos
// ============================================================
static bool PickFolderNative(std::wstring& outPath) {
    outPath.clear();

    IFileOpenDialog* dlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&dlg));
    if (FAILED(hr)) return false;

    DWORD options = 0;
    dlg->GetOptions(&options);
    dlg->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);

    hr = dlg->Show(nullptr);
    if (FAILED(hr)) { dlg->Release(); return false; }

    IShellItem* item = nullptr;
    hr = dlg->GetResult(&item);
    if (FAILED(hr) || !item) { dlg->Release(); return false; }

    PWSTR pszPath = nullptr;
    hr = item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath);
    if (SUCCEEDED(hr) && pszPath) {
        outPath = pszPath;
        CoTaskMemFree(pszPath);
    }

    item->Release();
    dlg->Release();
    return !outPath.empty();
}

static bool PickFilesNative(std::vector<std::wstring>& outPaths) {
    outPaths.clear();

    IFileOpenDialog* dlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&dlg));
    if (FAILED(hr)) return false;

    DWORD options = 0;
    dlg->GetOptions(&options);
    dlg->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);

    const COMDLG_FILTERSPEC filters[] = {
        { L"Audio", L"*.mp3;*.flac;*.wav;*.ogg;*.opus;*.m4a;*.aac;*.wma;*.aiff;*.alac;*.ape;*.wv;*.dsf;*.dff" },
        { L"Todos", L"*.*" },
    };
    dlg->SetFileTypes(2, filters);

    hr = dlg->Show(nullptr);
    if (FAILED(hr)) { dlg->Release(); return false; }

    IShellItemArray* items = nullptr;
    hr = dlg->GetResults(&items);
    if (FAILED(hr) || !items) { dlg->Release(); return false; }

    DWORD count = 0;
    items->GetCount(&count);
    for (DWORD i = 0; i < count; ++i) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, &item)) && item) {
            PWSTR pszPath = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                outPaths.push_back(pszPath);
                CoTaskMemFree(pszPath);
            }
            item->Release();
        }
    }
    items->Release();
    dlg->Release();
    return !outPaths.empty();
}

// ============================================================
// Serializar tracks de AUDIO
// ============================================================
static std::wstring TracksToJson(const std::vector<ScannedTrack>& tracks, const std::wstring& folder) {
    std::wstringstream ss;
    ss << L"{\"accion\":\"bibliotecaEscaneada\",\"ok\":true,";
    ss << L"\"carpeta\":\"" << AudioBridge::EscapeJsonW(folder) << L"\",";
    ss << L"\"tracks\":[";

    for (size_t i = 0; i < tracks.size(); ++i) {
        const auto& t = tracks[i];
        if (i > 0) ss << L",";
        ss << L"{";
        ss << L"\"path\":\""      << AudioBridge::EscapeJsonW(t.path) << L"\",";
        ss << L"\"filename\":\""  << AudioBridge::EscapeJsonA(t.filename) << L"\",";
        ss << L"\"title\":\""     << AudioBridge::EscapeJsonA(t.title) << L"\",";
        ss << L"\"artist\":\""    << AudioBridge::EscapeJsonA(t.artist) << L"\",";
        ss << L"\"album\":\""     << AudioBridge::EscapeJsonA(t.album) << L"\",";
        ss << L"\"genre\":\""     << AudioBridge::EscapeJsonA(t.genre) << L"\",";
        ss << L"\"year\":\""      << AudioBridge::EscapeJsonA(t.year) << L"\",";
        ss << L"\"codec\":\""     << AudioBridge::EscapeJsonA(t.codec) << L"\",";
        ss << L"\"container\":\"" << AudioBridge::EscapeJsonA(t.container) << L"\",";
        ss << L"\"duration\":"    << t.duration << L",";
        ss << L"\"filesize\":"    << t.filesize << L",";
        ss << L"\"sampleRate\":"  << t.sampleRate << L",";
        ss << L"\"channels\":"    << t.channels << L",";
        ss << L"\"bitDepth\":"    << t.bitDepth;
        if (!t.coverBase64.empty()) {
            ss << L",\"coverMime\":\""   << AudioBridge::EscapeJsonA(t.coverMime) << L"\",";
            ss << L"\"coverBase64\":\"" << AudioBridge::EscapeJsonA(t.coverBase64) << L"\"";
        }
        ss << L"}";
    }
    ss << L"]}";
    return ss.str();
}

// ============================================================
// Serializar vídeos
// ============================================================
static std::wstring VideosToJson(const std::vector<ScannedVideo>& videos, const std::wstring& folder,
                                 const std::wstring& categoriaId = L"",
                                 const std::wstring& carpetaId = L"") {
    std::wstringstream ss;
    ss << L"{\"accion\":\"videosEscaneados\",\"ok\":true,";
    ss << L"\"carpeta\":\"" << AudioBridge::EscapeJsonW(folder) << L"\",";
    // IDs opcionales: solo vienen en un re-escaneo (los reenvía tal cual el handler)
    if (!categoriaId.empty())
        ss << L"\"categoriaId\":\"" << AudioBridge::EscapeJsonW(categoriaId) << L"\",";
    if (!carpetaId.empty())
        ss << L"\"carpetaId\":\"" << AudioBridge::EscapeJsonW(carpetaId) << L"\",";
    ss << L"\"videos\":[";

    for (size_t i = 0; i < videos.size(); ++i) {
        const auto& v = videos[i];
        if (i > 0) ss << L",";
        ss << L"{";
        ss << L"\"path\":\""       << AudioBridge::EscapeJsonW(v.path) << L"\",";
        ss << L"\"filename\":\""   << AudioBridge::EscapeJsonA(v.filename) << L"\",";
        ss << L"\"title\":\""      << AudioBridge::EscapeJsonA(v.title) << L"\",";
        ss << L"\"container\":\""  << AudioBridge::EscapeJsonA(v.container) << L"\",";
        ss << L"\"videoCodec\":\"" << AudioBridge::EscapeJsonA(v.videoCodec) << L"\",";
        ss << L"\"audioCodec\":\"" << AudioBridge::EscapeJsonA(v.audioCodec) << L"\",";
        ss << L"\"duration\":"     << v.duration << L",";
        ss << L"\"filesize\":"     << v.filesize << L",";
        ss << L"\"width\":"        << v.width << L",";
        ss << L"\"height\":"       << v.height << L",";
        ss << L"\"fps\":"          << v.fps << L",";
        ss << L"\"bitrate\":"      << v.bitrate;
        ss << L"}";
    }
    ss << L"]}";
    return ss.str();
}

// ============================================================
// Envío por lotes
// ============================================================
static void EnviarVideosEnLotes(const std::vector<ScannedVideo>& videos,
                                 const std::wstring& folder,
                                 SendToWebViewFn sender,
                                 const std::wstring& categoriaId = L"",
                                 const std::wstring& carpetaId = L"") {
    if (!sender) return;

    constexpr size_t kBatchSize = 100;
    const size_t total = videos.size();

    if (total == 0 || total <= kBatchSize) {
        sender(VideosToJson(videos, folder, categoriaId, carpetaId));
        return;
    }

    for (size_t i = 0; i < total; i += kBatchSize) {
        size_t end = (std::min)(i + kBatchSize, total);
        std::vector<ScannedVideo> lote(videos.begin() + i, videos.begin() + end);
        sender(VideosToJson(lote, folder, categoriaId, carpetaId));
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// ============================================================
// Handlers de biblioteca de AUDIO
// ============================================================
void AudioBridge::HandleAbrirCarpetaBiblioteca(const std::wstring&) {
    std::wstring folder;
    if (!PickFolderNative(folder)) return;

    if (m_send) {
        m_send(L"{\"accion\":\"bibliotecaEscaneando\",\"carpeta\":\"" +
               EscapeJsonW(folder) + L"\"}");
    }

    SendToWebViewFn sender = m_send;
    std::thread([folder, sender]() {
        {
            std::wstring msg = L"[AudioBridge] Escaneando audio en: ";
            msg += folder;
            msg += L"\n";
            OutputDebugStringW(msg.c_str());
        }
        auto tracks = LibraryScanner::ScanFolder(folder, true);
        {
            std::wstring msg = L"[AudioBridge] Encontrados ";
            msg += std::to_wstring(tracks.size());
            msg += L" archivos de audio\n";
            OutputDebugStringW(msg.c_str());
        }
        std::wstring json = TracksToJson(tracks, folder);
        if (sender) sender(json);
    }).detach();
}

void AudioBridge::HandleAbrirArchivosBiblioteca(const std::wstring&) {
    std::vector<std::wstring> paths;
    if (!PickFilesNative(paths)) return;

    if (m_send) {
        m_send(L"{\"accion\":\"bibliotecaEscaneando\",\"carpeta\":\"(archivos seleccionados)\"}");
    }

    SendToWebViewFn sender = m_send;
    std::thread([paths, sender]() {
        std::vector<ScannedTrack> tracks;
        for (const auto& p : paths) {
            ScannedTrack tr;
            if (LibraryScanner::ScanFileSafe(p, tr)) {
                tracks.push_back(std::move(tr));
            }
        }
        std::wstring json = TracksToJson(tracks, L"");
        if (sender) sender(json);
    }).detach();
}

void AudioBridge::HandleEscanearCarpeta(const std::wstring& json) {
    std::wstring path = GetJsonString(json, L"path");
    if (path.empty()) return;
    bool rescan = GetJsonBool(json, L"rescan", false);

    if (m_send) {
        m_send(L"{\"accion\":\"bibliotecaEscaneando\",\"carpeta\":\"" +
               EscapeJsonW(path) + L"\"}");
    }

    SendToWebViewFn sender = m_send;
    std::thread([path, rescan, sender]() {
        auto tracks = LibraryScanner::ScanFolder(path, true);
        std::wstring out = TracksToJson(tracks, path);
        // Insertar el flag "rescan" antes del cierre
        if (rescan) {
            // Quitar la última '}' y añadir ,"rescan":true}
            if (!out.empty() && out.back() == L'}') {
                out.pop_back();
                out += L",\"rescan\":true}";
            }
        }
        if (sender) sender(out);
    }).detach();
}

// ============================================================
// Handlers de biblioteca de VÍDEO
// ============================================================
void AudioBridge::HandleAbrirCarpetaVideos(const std::wstring&) {
    std::wstring folder;
    if (!PickFolderNative(folder)) return;

    if (m_send) {
        m_send(L"{\"accion\":\"videosEscaneando\",\"carpeta\":\"" +
               EscapeJsonW(folder) + L"\"}");
    }

    SendToWebViewFn sender = m_send;
    std::thread([folder, sender]() {
        {
            std::wstring msg = L"[AudioBridge] Escaneando vídeos en: ";
            msg += folder;
            msg += L"\n";
            OutputDebugStringW(msg.c_str());
        }
        auto videos = LibraryScanner::ScanFolderVideos(folder, true);
        {
            std::wstring msg = L"[AudioBridge] Encontrados ";
            msg += std::to_wstring(videos.size());
            msg += L" vídeos\n";
            OutputDebugStringW(msg.c_str());
        }
        EnviarVideosEnLotes(videos, folder, sender);
    }).detach();
}

void AudioBridge::HandleEscanearCarpetaVideos(const std::wstring& json) {
    std::wstring path = GetJsonString(json, L"path");
    if (path.empty()) return;
    // IDs opcionales (re-escaneo al arrancar): se devuelven en cada lote
    std::wstring categoriaId = GetJsonString(json, L"categoriaId");
    std::wstring carpetaId   = GetJsonString(json, L"carpetaId");

    if (m_send) {
        m_send(L"{\"accion\":\"videosEscaneando\",\"carpeta\":\"" +
               EscapeJsonW(path) + L"\"}");
    }

    SendToWebViewFn sender = m_send;
    std::thread([path, categoriaId, carpetaId, sender]() {
        auto videos = LibraryScanner::ScanFolderVideos(path, true);
        EnviarVideosEnLotes(videos, path, sender, categoriaId, carpetaId);
    }).detach();
}

// ============================================================
// TRANSFERENCIA DE ARCHIVO ARRASTRADO (drag&drop)
// ============================================================

// Extrae el valor string de una clave SIN regex. GetJsonString usa std::wregex,
// que es recursivo en MSVC y desborda la pila con valores de cientos de KB
// (los chunks base64 son ~700 KB). Base64 no contiene escapes JSON.
static std::wstring ExtraerCampoRapido(const std::wstring& json, const std::wstring& key) {
    const std::wstring needle = L"\"" + key + L"\"";
    size_t p = json.find(needle);
    if (p == std::wstring::npos) return L"";
    p += needle.size();
    while (p < json.size() && (json[p] == L' ' || json[p] == L'\t')) ++p;
    if (p >= json.size() || json[p] != L':') return L"";
    ++p;
    while (p < json.size() && (json[p] == L' ' || json[p] == L'\t')) ++p;
    if (p >= json.size() || json[p] != L'"') return L"";
    ++p;
    size_t e = p;
    while (e < json.size() && json[e] != L'"') {
        if (json[e] == L'\\') ++e;   // saltar el carácter escapado
        ++e;
    }
    if (e > json.size()) e = json.size();
    return json.substr(p, e - p);
}

// Decodifica base64 a bytes (std::string), no a wstring.
static std::string Base64Decode(const std::wstring& encoded) {
    static const std::string chars =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    result.reserve(encoded.size() * 3 / 4);
    int val = 0, bits = -8;
    for (wchar_t c : encoded) {
        if (c == L'=') break;
        if (c > 127) continue;
        size_t pos = chars.find((char)c);
        if (pos == std::string::npos) continue;
        val = (val << 6) + (int)pos;
        bits += 6;
        if (bits >= 0) {
            result += (char)((val >> bits) & 0xFF);
            bits -= 8;
        }
    }
    return result;
}

void AudioBridge::HandleStartVideoTransfer(const std::wstring& json) {
    std::wstring id = GetJsonString(json, L"id");
    std::wstring name = GetJsonString(json, L"name");
    int64_t size = (int64_t)GetJsonDouble(json, L"size", 0.0);

    if (id.empty() || name.empty()) return;

    // Crear carpeta temp
    wchar_t tempPath[MAX_PATH];
    GetTempPathW(MAX_PATH, tempPath);
    std::wstring carpeta = std::wstring(tempPath) + L"CatsMediaplayer";
    CreateDirectoryW(carpeta.c_str(), nullptr);

    // Nombre único
    std::wstring safeName = name;
    for (auto& c : safeName) if (c == L'/' || c == L'\\' || c == L':' || c == L'*' ||
                                 c == L'?' || c == L'"' || c == L'<' || c == L'>' ||
                                 c == L'|') c = L'_';
    std::wstring tempFile = carpeta + L"\\drag_" + id + L"_" + safeName;

    if (m_transfer.active && m_transfer.stream.is_open()) {
        m_transfer.stream.close();
    }
    m_transfer.tempPath = tempFile;
    m_transfer.originalName = name;
    m_transfer.totalBytes = size;
    m_transfer.bytesWritten = 0;
    m_transfer.active = true;

    m_transfer.stream.clear();
    m_transfer.stream.open(tempFile, std::ios::binary | std::ios::trunc);
    OutputDebugStringW((L"[AudioBridge] Iniciando transfer de: " + name + L"\n").c_str());
}

void AudioBridge::HandleVideoChunk(const std::wstring& json) {
    if (!m_transfer.active || !m_transfer.stream.is_open()) return;

    std::wstring data = ExtraerCampoRapido(json, L"data");
    if (data.empty()) return;

    std::string decoded = Base64Decode(data);
    m_transfer.stream.write(decoded.data(), (std::streamsize)decoded.size());
    m_transfer.bytesWritten += (int64_t)decoded.size();
}

void AudioBridge::HandleEndVideoTransfer(const std::wstring& json) {
    (void)json;
    if (!m_transfer.active) return;

    bool ok = m_transfer.stream.is_open() && m_transfer.stream.good();
    if (m_transfer.stream.is_open()) {
        m_transfer.stream.close();
    }

    std::wstring finalPath = m_transfer.tempPath;
    std::wstring originalName = m_transfer.originalName;
    int64_t written = m_transfer.bytesWritten;
    m_transfer.active = false;

    {
        std::wstring msg = L"[AudioBridge] Transfer completado: ";
        msg += std::to_wstring(written) + L" bytes -> ";
        msg += finalPath + L"\n";
        OutputDebugStringW(msg.c_str());
    }

    // Notificar al JS con la ruta del archivo temporal
    std::wstringstream ss;
    ss << L"{\"accion\":\"videoDroppedReady\","
       << L"\"ok\":" << (ok ? L"true" : L"false") << L","
       << L"\"path\":\"" << EscapeJsonW(finalPath) << L"\","
       << L"\"originalName\":\"" << EscapeJsonW(originalName) << L"\","
       << L"\"size\":" << written << L"}";

    if (m_send) m_send(ss.str());
}

// ============================================================
// Reset seguro
// ============================================================
void AudioBridge::ResetAudioSafe() {
    // Esperar a que termine cualquier ApplyConfig pendiente antes de tocar el motor
    if (m_configThread.joinable()) {
        m_configThread.join();
    }

    try {
        if (m_player) { m_player->Stop(); m_player.reset(); }
        m_engine.Stop();

        AudioConfig safeCfg;
        safeCfg.mode = OutputMode::WasapiShared;
        safeCfg.deviceId = L"";
        safeCfg.sampleRate = 48000;
        safeCfg.bitDepth = 24;
        safeCfg.bufferPreset = 2;
        safeCfg.bitPerfect = false;
        safeCfg.exclusive = false;
        m_engine.ApplyConfig(safeCfg);
        m_engine.Stop();
    } catch (...) {}
}

// ============================================================
// Escritura de tags con TagLib
// ============================================================
static std::string Utf16ToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                                nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                        out.data(), n, nullptr, nullptr);
    return out;
}

// Entero inicial de un texto ("2019-05-01" -> 2019, "3/12" -> 3). -1 si no hay dígitos.
// Evita que std::stoi lance excepción con valores como "3/12" o fechas completas.
static int LeadingInt(const std::string& s) {
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    if (i >= s.size() || s[i] < '0' || s[i] > '9') return -1;
    long long v = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9' && v < 100000000) {
        v = v * 10 + (s[i] - '0');
        ++i;
    }
    return (int)v;
}

void AudioBridge::HandleSaveTrackTags(const std::wstring& json) {
    std::wstring path = GetJsonString(json, L"path");
    if (path.empty()) {
        if (m_send) m_send(L"{\"accion\":\"tagsSaved\",\"ok\":false,\"error\":\"Sin ruta\"}");
        return;
    }

    // Campos de texto
    std::string title   = Utf16ToUtf8(GetJsonString(json, L"title"));
    std::string artist  = Utf16ToUtf8(GetJsonString(json, L"artist"));
    std::string album   = Utf16ToUtf8(GetJsonString(json, L"album"));
    std::string albumA  = Utf16ToUtf8(GetJsonString(json, L"albumArtist"));
    std::string genre   = Utf16ToUtf8(GetJsonString(json, L"genre"));
    std::string year    = Utf16ToUtf8(GetJsonString(json, L"year"));
    std::string track   = Utf16ToUtf8(GetJsonString(json, L"track"));
    std::string disc    = Utf16ToUtf8(GetJsonString(json, L"disc"));
    std::string comment = Utf16ToUtf8(GetJsonString(json, L"comment"));

    const int yearNum  = LeadingInt(year);
    const int trackNum = LeadingInt(track);

    // Carátula nueva (opcional). Extracción SIN regex: el base64 puede pesar cientos de KB
    // y std::wregex desborda la pila (ver ExtraerCampoRapido).
    bool coverChanged = GetJsonBool(json, L"coverChanged", false);
    bool coverRemoved = GetJsonBool(json, L"coverRemoved", false);
    std::string coverMime = Utf16ToUtf8(GetJsonString(json, L"coverMime"));
    std::string coverData;
    if (coverChanged && !coverRemoved) {
        coverData = Base64Decode(ExtraerCampoRapido(json, L"coverBase64"));
    }

    // Extensión en minúsculas, con punto (".mp3", ".flac", ...)
    std::wstring ext;
    {
        size_t dot = path.find_last_of(L'.');
        if (dot != std::wstring::npos) ext = path.substr(dot);
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
    }

    bool ok = false;
    std::string error;

    try {
        // ─── MP3 (ID3v2) ───
        if (ext == L".mp3") {
            TagLib::MPEG::File f(path.c_str());
            if (!f.isValid()) {
                error = "Archivo MP3 no válido o sin permisos de escritura";
            } else {
                TagLib::ID3v2::Tag* tag = f.ID3v2Tag(true);

                if (!title.empty())   tag->setTitle(TagLib::String(title, TagLib::String::UTF8));
                if (!artist.empty())  tag->setArtist(TagLib::String(artist, TagLib::String::UTF8));
                if (!album.empty())   tag->setAlbum(TagLib::String(album, TagLib::String::UTF8));
                if (!genre.empty())   tag->setGenre(TagLib::String(genre, TagLib::String::UTF8));
                if (!comment.empty()) tag->setComment(TagLib::String(comment, TagLib::String::UTF8));
                if (yearNum >= 0)     tag->setYear((unsigned int)yearNum);
                if (trackNum >= 0)    tag->setTrack((unsigned int)trackNum);
                if (!albumA.empty()) {
                    auto* frm = new TagLib::ID3v2::TextIdentificationFrame("TPE2", TagLib::String::UTF8);
                    frm->setText(TagLib::String(albumA, TagLib::String::UTF8));
                    tag->removeFrames("TPE2");
                    tag->addFrame(frm);
                }
                if (!disc.empty()) {
                    auto* frm = new TagLib::ID3v2::TextIdentificationFrame("TPOS", TagLib::String::UTF8);
                    frm->setText(TagLib::String(disc, TagLib::String::UTF8));
                    tag->removeFrames("TPOS");
                    tag->addFrame(frm);
                }

                // Carátula
                if (coverRemoved) {
                    tag->removeFrames("APIC");
                } else if (coverChanged && !coverData.empty()) {
                    tag->removeFrames("APIC");
                    auto* apic = new TagLib::ID3v2::AttachedPictureFrame();
                    apic->setMimeType(coverMime.empty() ? "image/jpeg" : coverMime.c_str());
                    apic->setType(TagLib::ID3v2::AttachedPictureFrame::FrontCover);
                    apic->setPicture(TagLib::ByteVector(coverData.data(), (unsigned int)coverData.size()));
                    tag->addFrame(apic);
                }

                ok = f.save();
                if (!ok) error = "No se pudo guardar el MP3 (¿solo lectura o en uso?)";
            }
        }
        // ─── FLAC ───
        else if (ext == L".flac") {
            TagLib::FLAC::File f(path.c_str());
            if (!f.isValid()) {
                error = "Archivo FLAC no válido";
            } else {
                TagLib::Ogg::XiphComment* tag = f.xiphComment(true);
                if (!title.empty())   tag->setTitle(TagLib::String(title, TagLib::String::UTF8));
                if (!artist.empty())  tag->setArtist(TagLib::String(artist, TagLib::String::UTF8));
                if (!album.empty())   tag->setAlbum(TagLib::String(album, TagLib::String::UTF8));
                if (!genre.empty())   tag->setGenre(TagLib::String(genre, TagLib::String::UTF8));
                if (!comment.empty()) tag->setComment(TagLib::String(comment, TagLib::String::UTF8));
                if (yearNum >= 0)     tag->setYear((unsigned int)yearNum);
                if (trackNum >= 0)    tag->setTrack((unsigned int)trackNum);
                if (!albumA.empty())  tag->addField("ALBUMARTIST", TagLib::String(albumA, TagLib::String::UTF8), true);
                if (!disc.empty())    tag->addField("DISCNUMBER", TagLib::String(disc, TagLib::String::UTF8), true);

                if (coverChanged || coverRemoved) {
                    f.removePictures();
                    if (!coverRemoved && !coverData.empty()) {
                        auto* pic = new TagLib::FLAC::Picture();
                        pic->setMimeType(coverMime.empty() ? "image/jpeg" : coverMime.c_str());
                        pic->setType(TagLib::FLAC::Picture::FrontCover);
                        pic->setData(TagLib::ByteVector(coverData.data(), (unsigned int)coverData.size()));
                        f.addPicture(pic);
                    }
                }

                ok = f.save();
                if (!ok) error = "No se pudo guardar el FLAC (¿solo lectura o en uso?)";
            }
        }
        // ─── M4A / MP4 ───
        else if (ext == L".m4a" || ext == L".mp4") {
            TagLib::MP4::File f(path.c_str());
            if (!f.isValid()) {
                error = "Archivo M4A/MP4 no válido";
            } else {
                TagLib::MP4::Tag* tag = f.tag();
                if (!title.empty())   tag->setTitle(TagLib::String(title, TagLib::String::UTF8));
                if (!artist.empty())  tag->setArtist(TagLib::String(artist, TagLib::String::UTF8));
                if (!album.empty())   tag->setAlbum(TagLib::String(album, TagLib::String::UTF8));
                if (!genre.empty())   tag->setGenre(TagLib::String(genre, TagLib::String::UTF8));
                if (!comment.empty()) tag->setComment(TagLib::String(comment, TagLib::String::UTF8));
                if (yearNum >= 0)     tag->setYear((unsigned int)yearNum);
                if (trackNum >= 0)    tag->setTrack((unsigned int)trackNum);

                if (coverChanged && !coverRemoved && !coverData.empty()) {
                    TagLib::MP4::CoverArt::Format fmt = TagLib::MP4::CoverArt::JPEG;
                    if (coverMime.find("png") != std::string::npos)
                        fmt = TagLib::MP4::CoverArt::PNG;
                    TagLib::MP4::CoverArt art(fmt,
                        TagLib::ByteVector(coverData.data(), (unsigned int)coverData.size()));
                    TagLib::MP4::CoverArtList arts;
                    arts.append(art);
                    tag->setItem("covr", TagLib::MP4::Item(arts));
                } else if (coverRemoved) {
                    tag->removeItem("covr");
                }

                ok = f.save();
                if (!ok) error = "No se pudo guardar el M4A (¿solo lectura o en uso?)";
            }
        }
        // ─── Otros formatos (OGG, Opus, WAV, ...) vía FileRef: solo campos básicos, sin carátula ───
        else {
            TagLib::FileRef f(path.c_str());
            if (!f.isNull() && f.tag()) {
                if (!title.empty())   f.tag()->setTitle(TagLib::String(title, TagLib::String::UTF8));
                if (!artist.empty())  f.tag()->setArtist(TagLib::String(artist, TagLib::String::UTF8));
                if (!album.empty())   f.tag()->setAlbum(TagLib::String(album, TagLib::String::UTF8));
                if (!genre.empty())   f.tag()->setGenre(TagLib::String(genre, TagLib::String::UTF8));
                if (!comment.empty()) f.tag()->setComment(TagLib::String(comment, TagLib::String::UTF8));
                if (yearNum >= 0)     f.tag()->setYear((unsigned int)yearNum);
                if (trackNum >= 0)    f.tag()->setTrack((unsigned int)trackNum);
                ok = f.save();
                if (!ok) error = "No se pudo guardar el archivo (¿solo lectura o en uso?)";
            } else {
                error = "Formato no soportado para escritura de tags";
            }
        }
    } catch (const std::exception& e) {
        error = std::string("Excepción: ") + e.what();
        ok = false;
    } catch (...) {
        error = "Excepción desconocida al guardar tags";
        ok = false;
    }

    // Enviar respuesta (EscapeJsonA convierte UTF-8 → UTF-16 correctamente)
    if (m_send) {
        std::wstringstream ss;
        ss << L"{\"accion\":\"tagsSaved\",";
        ss << L"\"ok\":" << (ok ? L"true" : L"false");
        if (!ok) {
            ss << L",\"error\":\"" << EscapeJsonA(error) << L"\"";
        }
        ss << L"}";
        m_send(ss.str());
    }
}
