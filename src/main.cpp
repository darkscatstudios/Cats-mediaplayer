// Cats Mediaplayer — WebView2 wrapper + AudioEngine nativo (WASAPI) + FFmpeg + libmpv

#include <windows.h>
#include <wrl.h>
#include <wil/com.h>
#include <WebView2.h>
#include <dwmapi.h>
#include <shlwapi.h>
#include <commdlg.h>
#include <shlobj.h>
#include <filesystem>
#include <string>
#include <vector>
#include <cstdio>
#include <regex>
#include <memory>
#include <thread>

#include <winhttp.h>

#include "AudioBridge.h"
#include "MpvBridge.h"
#include "StatsWindow.h"

using namespace Microsoft::WRL;

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "winhttp.lib")

static wil::com_ptr<ICoreWebView2Controller> g_controller;
static wil::com_ptr<ICoreWebView2>           g_webview;
static HWND                                   g_hwnd = nullptr;
static bool                                   g_fullscreen = false;
static WINDOWPLACEMENT                        g_wpPrev = { sizeof(g_wpPrev) };

static AudioBridge                            g_audioBridge;
static MpvBridge                              g_mpvBridge;
static StatsWindow                            g_statsWindow;

// Mensaje para pasar JSON desde cualquier hilo al hilo de UI (WebView2 es STA:
// PostWebMessageAsJson solo puede llamarse desde el hilo que creó el WebView).
static constexpr UINT WM_APP_POSTJSON = WM_APP + 1;

static void PostJsonAlHiloUI(const std::wstring& json) {
    if (!g_hwnd) return;
    auto* p = new std::wstring(json);
    if (!PostMessageW(g_hwnd, WM_APP_POSTJSON, 0, reinterpret_cast<LPARAM>(p))) delete p;
}

const COLORREF BG_COLOR    = RGB(10, 6, 18);
const COLORREF TITLE_COLOR = RGB(10, 6, 18);
const COLORREF BORDER_COLOR = RGB(139, 92, 246);

// ============================================================
// Helpers JSON minimalistas
// ============================================================
static std::wstring ExtraerJsonString(const std::wstring& json, const std::wstring& key) {
    std::wstring pattern = L"\"" + key + L"\"\\s*:\\s*\"((?:[^\"\\\\]|\\\\.)*)\"";
    std::wregex re(pattern);
    std::wsmatch m;
    if (std::regex_search(json, m, re) && m.size() > 1) {
        std::wstring val = m[1].str();
        std::wstring out;
        for (size_t i = 0; i < val.size(); ++i) {
            if (val[i] == L'\\' && i + 1 < val.size()) {
                wchar_t c = val[i + 1];
                if (c == L'"')  { out += L'"';  i++; continue; }
                if (c == L'\\') { out += L'\\'; i++; continue; }
                if (c == L'/')  { out += L'/';  i++; continue; }
                if (c == L'n')  { out += L'\n'; i++; continue; }
                if (c == L'r')  { out += L'\r'; i++; continue; }
                if (c == L't')  { out += L'\t'; i++; continue; }
            }
            out += val[i];
        }
        return out;
    }
    return L"";
}

static double ExtraerJsonDouble(const std::wstring& json, const std::wstring& key, double def) {
    std::wstring pattern = L"\"" + key + L"\"\\s*:\\s*(-?[0-9]*\\.?[0-9]+)";
    std::wregex re(pattern);
    std::wsmatch m;
    if (std::regex_search(json, m, re) && m.size() > 1) {
        return std::wcstod(m[1].str().c_str(), nullptr);
    }
    return def;
}

static bool ExtraerJsonBool(const std::wstring& json, const std::wstring& key, bool def) {
    std::wstring pattern = L"\"" + key + L"\"\\s*:\\s*(true|false)";
    std::wregex re(pattern);
    std::wsmatch m;
    if (std::regex_search(json, m, re) && m.size() > 1) return m[1].str() == L"true";
    return def;
}

static std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &out[0], n, nullptr, nullptr);
    return out;
}

static std::wstring AccionDe(const std::wstring& json) {
    const std::wstring k = L"\"accion\"";
    size_t p = json.find(k);
    if (p == std::wstring::npos) return L"";
    p = json.find(L':', p + k.size());
    if (p == std::wstring::npos) return L"";
    p = json.find(L'"', p + 1);
    if (p == std::wstring::npos) return L"";
    size_t e = json.find(L'"', p + 1);
    if (e == std::wstring::npos) return L"";
    return json.substr(p + 1, e - p - 1);
}

static bool EsAccionAudio(const std::wstring& a) {
    static const wchar_t* const k[] = {
        L"configAudio", L"listarDispositivosAudio", L"testTone", L"audioStop",
        L"audioSetVolume", L"audioOpenFile", L"audioPause", L"audioResume",
        L"audioSeek", L"audioGetStatus", L"saveTrackTags",
        L"setAudioEq",
        L"abrirCarpetaBiblioteca", L"abrirArchivosBiblioteca", L"escanearCarpeta",
        L"abrirCarpetaVideos", L"escanearCarpetaVideos",
        L"startVideoTransfer", L"videoChunk", L"endVideoTransfer"
    };
    for (const wchar_t* s : k) if (a == s) return true;
    return false;
}

// ============================================================
// Utilidades
// ============================================================
static std::wstring ExeDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    PathRemoveFileSpecW(buf);
    return std::wstring(buf);
}

static std::wstring EscaparJS(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 16);
    for (wchar_t c : s) {
        if (c == L'\\') out += L"\\\\";
        else if (c == L'\'') out += L"\\'";
        else if (c == L'\n') out += L"\\n";
        else if (c == L'\r') out += L"\\r";
        else out += c;
    }
    return out;
}

static void AplicarModoOscuroTitulo(HWND hwnd) {
    BOOL dark = TRUE;
    const DWORD DWMWA_USE_IMMERSIVE_DARK_MODE_OLD = 19;
    const DWORD DWMWA_USE_IMMERSIVE_DARK_MODE_NEW = 20;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_NEW, &dark, sizeof(dark));
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_OLD, &dark, sizeof(dark));

    COLORREF titulo = TITLE_COLOR;
    const DWORD DWMWA_CAPTION_COLOR = 35;
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &titulo, sizeof(titulo));

    COLORREF borde = BORDER_COLOR;
    const DWORD DWMWA_BORDER_COLOR = 34;
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borde, sizeof(borde));
}

static std::wstring AbrirDialogoArchivo(HWND hwnd) {
    OPENFILENAMEW ofn = {};
    wchar_t file[MAX_PATH] = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter =
        L"Media\0*.mp4;*.mkv;*.avi;*.mov;*.webm;*.m4v;*.flv;*.wmv;*.ts;"
        L"*.mp3;*.flac;*.wav;*.ogg;*.opus;*.m4a;*.aac;*.wma;*.aiff;*.alac\0"
        L"Video\0*.mp4;*.mkv;*.avi;*.mov;*.webm;*.m4v\0"
        L"Audio\0*.mp3;*.flac;*.wav;*.ogg;*.opus;*.m4a;*.aac\0"
        L"Todos\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

    if (GetOpenFileNameW(&ofn)) return std::wstring(file);
    return L"";
}

static std::wstring AbrirDialogoSubtitulos(HWND hwnd) {
    OPENFILENAMEW ofn = {};
    wchar_t file[MAX_PATH] = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"Subtitulos\0*.srt;*.vtt;*.ass;*.ssa;*.sub\0Todos\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

    if (GetOpenFileNameW(&ofn)) return std::wstring(file);
    return L"";
}

static void EjecutarJS(const std::wstring& js) {
    if (g_webview) g_webview->ExecuteScript(js.c_str(), nullptr);
}

// ============================================================
// Coordinación entre motores
// ============================================================
static void SincronizarAudioMpv(const std::wstring& msg) {
    std::wstring mode = ExtraerJsonString(msg, L"mode");
    bool exclusivo = ExtraerJsonBool(msg, L"exclusive", false) || mode == L"wasapi-exclusive";
    g_mpvBridge.SetAudioExclusive(exclusivo);
    g_mpvBridge.SetAudioDevice(ExtraerJsonString(msg, L"device"));
}

static void PausarAudioNativo() {
    g_audioBridge.HandleMessage(L"{\"accion\":\"audioPause\"}");
}

// ============================================================
// Proxy HTTP para la radio online
// La UI se sirve desde file://, así que fetch() a APIs externas daría CORS.
// Aquí además se fija un User-Agent propio, que radio-browser.info exige.
// Respuesta: { accion:"httpGetResult", id, ok, status, body|error }
// ============================================================
static void HttpGetAsync(const std::wstring& url, const std::wstring& id) {
    if (url.rfind(L"http://", 0) != 0 && url.rfind(L"https://", 0) != 0) return;

    std::thread([url, id]() {
        bool ok = false;
        int status = 0;
        std::string body;
        std::wstring error;

        HINTERNET hSession = nullptr, hConnect = nullptr, hRequest = nullptr;
        do {
            URL_COMPONENTS uc = {};
            uc.dwStructSize = sizeof(uc);
            wchar_t host[256] = {};
            wchar_t path[2048] = {};
            uc.lpszHostName = host;  uc.dwHostNameLength = 255;
            uc.lpszUrlPath  = path;  uc.dwUrlPathLength  = 2047;

            if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &uc)) { error = L"URL invalida"; break; }

            hSession = WinHttpOpen(L"CatsMediaplayer/1.0",
                                   WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            if (!hSession) { error = L"WinHttpOpen"; break; }
            WinHttpSetTimeouts(hSession, 8000, 8000, 10000, 15000);

            hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
            if (!hConnect) { error = L"WinHttpConnect"; break; }

            const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
            hRequest = WinHttpOpenRequest(hConnect, L"GET", path, nullptr,
                                          WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
            if (!hRequest) { error = L"WinHttpOpenRequest"; break; }

            WinHttpAddRequestHeaders(hRequest,
                L"Accept: application/json\r\nAccept-Encoding: identity\r\n",
                (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);

            if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                    nullptr, 0, 0, 0)) { error = L"SendRequest"; break; }
            if (!WinHttpReceiveResponse(hRequest, nullptr)) { error = L"ReceiveResponse"; break; }

            DWORD st = 0, stLen = sizeof(st);
            WinHttpQueryHeaders(hRequest,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &st, &stLen, WINHTTP_NO_HEADER_INDEX);
            status = (int)st;

            char buf[8192];
            DWORD read = 0;
            const size_t kMax = 4u * 1024u * 1024u;
            while (WinHttpReadData(hRequest, buf, sizeof(buf), &read) && read > 0) {
                body.append(buf, read);
                if (body.size() >= kMax) break;
            }
            ok = (status >= 200 && status < 300);
            if (!ok) error = L"HTTP " + std::to_wstring(status);
        } while (false);

        if (hRequest) WinHttpCloseHandle(hRequest);
        if (hConnect) WinHttpCloseHandle(hConnect);
        if (hSession) WinHttpCloseHandle(hSession);

        std::wstring payload = L"{\"accion\":\"httpGetResult\",\"id\":\"" +
                               AudioBridge::EscapeJsonW(id) + L"\",\"ok\":";
        payload += ok ? L"true" : L"false";
        payload += L",\"status\":" + std::to_wstring(status);
        if (ok) payload += L",\"body\":\"" + AudioBridge::EscapeJsonA(body) + L"\"";
        else    payload += L",\"error\":\"" + AudioBridge::EscapeJsonW(error) + L"\"";
        payload += L"}";

        PostJsonAlHiloUI(payload);
    }).detach();
}


// ============================================================
// Router de mensajes
// ============================================================
static void ToggleFullscreen(HWND hwnd);

static HRESULT OnWebMessage(ICoreWebView2* /*sender*/,
                             ICoreWebView2WebMessageReceivedEventArgs* args) {
    wil::unique_cotaskmem_string raw;
    if (FAILED(args->TryGetWebMessageAsString(&raw))) {
        if (FAILED(args->get_WebMessageAsJson(&raw))) return S_OK;
    }

    std::wstring msg(raw.get());

    std::wstring accion = AccionDe(msg);
    if (accion.empty() && msg.find(L'{') == std::wstring::npos) accion = msg;

    // --- Archivo arrastrado sobre la interfaz web (WebView2 nos da la ruta física) ---
    if (accion == L"archivoSoltado") {
        wil::com_ptr<ICoreWebView2WebMessageReceivedEventArgs2> args2;
        if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&args2)))) {
            wil::com_ptr<ICoreWebView2ObjectCollectionView> objs;
            if (SUCCEEDED(args2->get_AdditionalObjects(&objs)) && objs) {
                UINT32 count = 0;
                objs->get_Count(&count);
                for (UINT32 i = 0; i < count; ++i) {
                    wil::com_ptr<IUnknown> unk;
                    if (FAILED(objs->GetValueAtIndex(i, &unk)) || !unk) continue;
                    wil::com_ptr<ICoreWebView2File> file;
                    if (FAILED(unk->QueryInterface(IID_PPV_ARGS(&file)))) continue;
                    wil::unique_cotaskmem_string path;
                    if (SUCCEEDED(file->get_Path(&path)) && path) {
                        EjecutarJS(L"window.cargarArchivoNativo('" + EscaparJS(path.get()) + L"');");
                        break;
                    }
                }
            }
        }
        return S_OK;
    }

    // --- Audio bridge (audio + biblioteca audio y vídeo) ---
    if (EsAccionAudio(accion)) {
        if (accion == L"configAudio") SincronizarAudioMpv(msg);

        // Ecualizador: la UI manda la cadena 'af' ya construida para mpv (vídeo).
        // Después, AudioBridge::HandleSetAudioEq aplica el EQ al motor WASAPI (música).
        if (accion == L"setAudioEq") {
            g_mpvBridge.SetAudioFilter(ExtraerJsonString(msg, L"af"));
        }

        if ((accion == L"audioOpenFile" || accion == L"audioResume") && g_mpvBridge.IsPlaying()) {
            g_mpvBridge.Pause();
        }
        g_audioBridge.HandleMessage(msg);
        return S_OK;
    }

    // --- Vídeo bridge (mpv) ---
    if (accion == L"playVideoNative") {        std::wstring path = ExtraerJsonString(msg, L"path");
        OutputDebugStringW((L"[main] playVideoNative: " + path + L"\n").c_str());
        if (!path.empty()) {
            PausarAudioNativo();
            g_mpvBridge.ShowSurface();
            bool ok = g_mpvBridge.Play(path);
            OutputDebugStringW((L"[main] mpv.Play devolvio: " +
                               std::to_wstring(ok ? 1 : 0) + L"\n").c_str());
        } else {
            OutputDebugStringW(L"[main] playVideoNative SIN PATH\n");
        }
        return S_OK;
    }
    // Streaming de audio (radio): mpv reproduce la URL pero NO se muestra la
    // superficie nativa, para no tapar la interfaz.
    if (accion == L"playStreamNative") {
        std::wstring path = ExtraerJsonString(msg, L"path");
        if (!path.empty()) {
            PausarAudioNativo();
            g_mpvBridge.HideSurface();
            g_mpvBridge.Play(path);
        }
        return S_OK;
    }

    if (accion == L"pauseVideoNative")  { g_mpvBridge.Pause();  return S_OK; }
    if (accion == L"resumeVideoNative") { g_mpvBridge.Resume(); return S_OK; }
    if (accion == L"stopVideoNative") {
        g_mpvBridge.Stop();
        g_mpvBridge.HideSurface();
        return S_OK;
    }
    if (accion == L"toggleFullscreenNative") {
        ToggleFullscreen(g_hwnd);
        return S_OK;
    }
    if (accion == L"hideVideoSurface") { g_mpvBridge.HideSurface(); return S_OK; }
    if (accion == L"showVideoSurface") { g_mpvBridge.ShowSurface(); return S_OK; }
    if (accion == L"seekVideoNative") {
        g_mpvBridge.Seek(ExtraerJsonDouble(msg, L"seconds", 0.0));
        return S_OK;
    }
    if (accion == L"setVideoVolume") {
        g_mpvBridge.SetVolume(ExtraerJsonDouble(msg, L"volume", 1.0));
        return S_OK;
    }
    if (accion == L"setVideoBounds") {
        int x = (int)ExtraerJsonDouble(msg, L"x", 0);
        int y = (int)ExtraerJsonDouble(msg, L"y", 0);
        int w = (int)ExtraerJsonDouble(msg, L"w", 0);
        int h = (int)ExtraerJsonDouble(msg, L"h", 0);
        g_mpvBridge.SetSurfaceBounds(x, y, w, h);
        return S_OK;
    }
    if (accion == L"showStatsWindow") {
        OutputDebugStringW(L"[main] showStatsWindow RECIBIDO\n");
        int x = (int)ExtraerJsonDouble(msg, L"x", 16);
        int y = (int)ExtraerJsonDouble(msg, L"y", 16);
        OutputDebugStringW((L"[main] showStatsWindow x=" + std::to_wstring(x) +
                            L" y=" + std::to_wstring(y) + L"\n").c_str());
        bool ok = g_statsWindow.Create(g_mpvBridge.VideoHwnd());
        OutputDebugStringW((L"[main] StatsWindow.Create = " +
                            std::to_wstring(ok ? 1 : 0) + L"\n").c_str());
        if (ok) {
            g_statsWindow.Show(x, y);
            OutputDebugStringW(L"[main] showStatsWindow -> Show() OK\n");
        }
        return S_OK;
    }
    if (accion == L"hideStatsWindow") {
        g_statsWindow.Hide();
        return S_OK;
    }
    if (accion == L"moveStatsWindow") {
        int x = (int)ExtraerJsonDouble(msg, L"x", 16);
        int y = (int)ExtraerJsonDouble(msg, L"y", 16);
        g_statsWindow.SetPosition(x, y);
        return S_OK;
    }
    if (accion == L"updateStatsText") {
        std::wstring text = ExtraerJsonString(msg, L"text");
        g_statsWindow.SetText(text);
        return S_OK;
    }
    if (accion == L"setMpvAudioExclusive") {
        g_mpvBridge.SetAudioExclusive(ExtraerJsonBool(msg, L"exclusive", false));
        return S_OK;
    }
    if (accion == L"skipVideo") {
        g_mpvBridge.SkipSeconds(ExtraerJsonDouble(msg, L"seconds", 0.0));
        return S_OK;
    }
    if (accion == L"setVideoSpeed") {
        g_mpvBridge.SetSpeed(ExtraerJsonDouble(msg, L"speed", 1.0));
        return S_OK;
    }
    if (accion == L"takeVideoSnapshot") {
        std::wstring dir;
        wchar_t* picturesPath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &picturesPath))) {
            dir = picturesPath;
        } else {
            dir = ExeDir();
        }
        if (picturesPath) CoTaskMemFree(picturesPath);
        g_mpvBridge.TakeScreenshot(dir);
        return S_OK;
    }
    if (accion == L"loadVideoSubtitle") {
        std::wstring path = ExtraerJsonString(msg, L"path");
        if (!path.empty()) g_mpvBridge.LoadSubtitle(path);
        return S_OK;
    }
    if (accion == L"setVideoABLoop") {
        double a = ExtraerJsonDouble(msg, L"a", -1.0);
        double b = ExtraerJsonDouble(msg, L"b", -1.0);
        if (a >= 0 && b > a) g_mpvBridge.SetABLoop(a, b);
        return S_OK;
    }
    if (accion == L"clearVideoABLoop") {
        g_mpvBridge.ClearABLoop();
        return S_OK;
    }
    if (accion == L"setVideoAudioTrack") {
        g_mpvBridge.SetAudioTrack((int)ExtraerJsonDouble(msg, L"id", -1));
        return S_OK;
    }
    if (accion == L"setVideoSubtitleTrack") {
        g_mpvBridge.SetSubtitleTrack((int)ExtraerJsonDouble(msg, L"id", -1));
        return S_OK;
    }
    if (accion == L"setVideoFilters") {
        double b = ExtraerJsonDouble(msg, L"brightness", 100.0);
        double c = ExtraerJsonDouble(msg, L"contrast", 100.0);
        double s = ExtraerJsonDouble(msg, L"saturation", 100.0);
        std::wstring preset = ExtraerJsonString(msg, L"preset");
        g_mpvBridge.SetVideoFilters(b, c, s, preset);
        return S_OK;
    }
    if (accion == L"setSubConfig") {
        double delay = ExtraerJsonDouble(msg, L"delay", 0.0);
        int scale = (int)ExtraerJsonDouble(msg, L"scale", 100.0);
        int pos = (int)ExtraerJsonDouble(msg, L"pos", 100.0);
        g_mpvBridge.SetSubConfig(delay, scale, pos);
        return S_OK;
    }
    if (accion == L"configVideo") {
        MpvBridge::VideoConfig cfg;
        cfg.hwdec        = WideToUtf8(ExtraerJsonString(msg, L"hwdec"));
        cfg.scale        = WideToUtf8(ExtraerJsonString(msg, L"scale"));
        cfg.toneMapping  = WideToUtf8(ExtraerJsonString(msg, L"toneMapping"));
        cfg.videoSync    = WideToUtf8(ExtraerJsonString(msg, L"videoSync"));
        cfg.subAuto      = WideToUtf8(ExtraerJsonString(msg, L"subAuto"));
        cfg.deband       = ExtraerJsonBool(msg, L"deband", true);
        cfg.interpolation = ExtraerJsonBool(msg, L"interpolation", false);
        cfg.preservePitch = ExtraerJsonBool(msg, L"preservePitch", true);

        // Valores por defecto si vienen vacíos
        if (cfg.hwdec.empty())       cfg.hwdec = "auto-safe";
        if (cfg.scale.empty())       cfg.scale = "ewa_lanczossharp";
        if (cfg.toneMapping.empty()) cfg.toneMapping = "bt.2390";
        if (cfg.videoSync.empty())   cfg.videoSync = "audio";
        if (cfg.subAuto.empty())     cfg.subAuto = "fuzzy";

        g_mpvBridge.ApplyVideoConfig(cfg);
        return S_OK;
    }

    // --- Proxy HTTP (radio online, metadatos...) ---
    if (accion == L"httpGet") {
        std::wstring url = ExtraerJsonString(msg, L"url");
        std::wstring id  = ExtraerJsonString(msg, L"id");
        if (!url.empty()) HttpGetAsync(url, id);
        return S_OK;
    }

    // --- Mensajes nativos existentes ---
    if (accion == L"abrirArchivo") {
        std::wstring ruta = AbrirDialogoArchivo(g_hwnd);
        if (!ruta.empty()) {
            std::wstring js = L"window.cargarArchivoNativo('" + EscaparJS(ruta) + L"');";
            EjecutarJS(js);
        }
    }
    else if (accion == L"abrirSubtitulos") {
        std::wstring ruta = AbrirDialogoSubtitulos(g_hwnd);
        if (!ruta.empty()) {
            std::wstring js = L"window.cargarSubtitulosNativos('" + EscaparJS(ruta) + L"');";
            EjecutarJS(js);
        }
    }
    else if (accion == L"cerrar") {
        PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    }
    else if (accion == L"minimizar") {
        ShowWindow(g_hwnd, SW_MINIMIZE);
    }
    else {
        OutputDebugStringW((L"[main] accion desconocida: " + accion + L"\n").c_str());
    }

    return S_OK;
}

// ============================================================
// Configuración WebView2
// ============================================================
static void ConfigurarWebView() {
    wil::com_ptr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(g_webview->get_Settings(&settings))) {
        settings->put_IsStatusBarEnabled(FALSE);
        settings->put_AreDefaultContextMenusEnabled(FALSE);
        settings->put_AreDevToolsEnabled(TRUE);
        settings->put_IsZoomControlEnabled(FALSE);
        settings->put_AreHostObjectsAllowed(FALSE);

        wil::com_ptr<ICoreWebView2Settings3> s3;
        if (SUCCEEDED(settings->QueryInterface(IID_PPV_ARGS(&s3)))) {
            s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
        }
    }

    wil::com_ptr<ICoreWebView2Controller2> ctrl2;
    if (SUCCEEDED(g_controller->QueryInterface(IID_PPV_ARGS(&ctrl2)))) {
        COREWEBVIEW2_COLOR bg = { 255, 10, 6, 18 };
        ctrl2->put_DefaultBackgroundColor(bg);
    }

    g_webview->add_NewWindowRequested(
        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                args->put_Handled(TRUE);
                return S_OK;
            }).Get(), nullptr);

    g_webview->add_WebMessageReceived(
        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [](ICoreWebView2* s, ICoreWebView2WebMessageReceivedEventArgs* a) -> HRESULT {
                return OnWebMessage(s, a);
            }).Get(), nullptr);
}

static void ToggleFullscreen(HWND hwnd) {
    if (!g_fullscreen) {
        GetWindowPlacement(hwnd, &g_wpPrev);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfo(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        SetWindowLongPtr(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN);
        SetWindowPos(hwnd, HWND_TOP,
            mi.rcMonitor.left, mi.rcMonitor.top,
            mi.rcMonitor.right - mi.rcMonitor.left,
            mi.rcMonitor.bottom - mi.rcMonitor.top,
            SWP_FRAMECHANGED);
        g_fullscreen = true;
    } else {
        SetWindowLongPtr(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN);
        SetWindowPlacement(hwnd, &g_wpPrev);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        g_fullscreen = false;
    }
    // Avisar a JS para que recalcule los bounds de mpv
    if (g_webview) {
        g_webview->ExecuteScript(
            L"if (typeof actualizarBoundsMpv === 'function') setTimeout(actualizarBoundsMpv, 80);",
            nullptr);
    }
}

// ============================================================
// WndProc
// ============================================================
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_SIZE:
            if (g_controller) {
                RECT bounds;
                GetClientRect(hwnd, &bounds);
                g_controller->put_Bounds(bounds);
            }
            if (g_webview) {
                g_webview->ExecuteScript(
                    L"if (typeof onWindowResize === 'function') onWindowResize();",
                    nullptr);
            }
            return 0;

        case WM_ERASEBKGND: {
            HDC hdc = (HDC)wParam;
            RECT rect;
            GetClientRect(hwnd, &rect);
            HBRUSH brush = CreateSolidBrush(BG_COLOR);
            FillRect(hdc, &rect, brush);
            DeleteObject(brush);
            return 1;
        }

        case WM_APP_POSTJSON: {
            std::unique_ptr<std::wstring> json(reinterpret_cast<std::wstring*>(lParam));
            if (json && g_webview) g_webview->PostWebMessageAsJson(json->c_str());
            return 0;
        }

        case WM_CLOSE:
            g_statsWindow.Destroy();     // hija de la superficie de vídeo → destruir antes
            g_mpvBridge.Shutdown();
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_F11) { ToggleFullscreen(hwnd); return 0; }
            if (wParam == VK_F12) { if (g_webview) g_webview->OpenDevToolsWindow(); return 0; }
            if (wParam == VK_F5)  { if (g_webview) g_webview->Reload(); return 0; }
            break;

        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = (MINMAXINFO*)lParam;
            mmi->ptMinTrackSize.x = 900;
            mmi->ptMinTrackSize.y = 600;
            return 0;
        }
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

// ============================================================
// Inicializar WebView2
// ============================================================
static void InicializarWebView(HINSTANCE /*hInstance*/) {
    std::wstring userDataFolder;
    {
        wchar_t* appDataPath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appDataPath))) {
            userDataFolder = std::wstring(appDataPath) + L"\\CatsMediaplayerWeb\\userdata";
            CoTaskMemFree(appDataPath);
        } else {
            wchar_t tempPath[MAX_PATH];
            if (GetTempPathW(MAX_PATH, tempPath)) {
                userDataFolder = std::wstring(tempPath) + L"CatsMediaplayerWeb_userdata";
            } else {
                userDataFolder = ExeDir() + L"\\userdata";
            }
        }
    }

    {
        std::wstring parent = userDataFolder.substr(0, userDataFolder.find_last_of(L'\\'));
        CreateDirectoryW(parent.c_str(), nullptr);
        CreateDirectoryW(userDataFolder.c_str(), nullptr);
    }

    {
        std::wstring testFile = userDataFolder + L"\\_write_test.tmp";
        HANDLE h = CreateFileW(testFile.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            wchar_t buf[512];
            swprintf_s(buf,
                L"No se puede escribir en la carpeta de datos:\n\n%s\n\n"
                L"Error del sistema: %lu",
                userDataFolder.c_str(), GetLastError());
            MessageBoxW(nullptr, buf, L"Cats Mediaplayer", MB_ICONERROR);
            PostQuitMessage(1);
            return;
        }
        CloseHandle(h);
        DeleteFileW(testFile.c_str());
    }

    auto envHandler = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
        [userDataFolder](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
            if (FAILED(result)) {
                wchar_t buf[640];
                swprintf_s(buf,
                    L"No se pudo crear el entorno WebView2.\n\n"
                    L"HRESULT: 0x%08X\n\n"
                    L"Carpeta de datos: %s",
                    (unsigned)result, userDataFolder.c_str());
                MessageBoxW(nullptr, buf, L"Cats Mediaplayer", MB_ICONERROR);
                PostQuitMessage(1);
                return result;
            }

            env->CreateCoreWebView2Controller(g_hwnd,
                Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                    [](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
                        if (FAILED(result) || !controller) {
                            wchar_t buf[256];
                            swprintf_s(buf,
                                L"No se pudo crear el controlador WebView2.\n\nHRESULT: 0x%08X",
                                (unsigned)result);
                            MessageBoxW(nullptr, buf, L"Error", MB_ICONERROR);
                            PostQuitMessage(1);
                            return result;
                        }

                        g_controller = controller;
                        controller->get_CoreWebView2(&g_webview);

                        RECT bounds;
                        GetClientRect(g_hwnd, &bounds);
                        controller->put_Bounds(bounds);

                        ConfigurarWebView();

                        // El AudioBridge envía también desde hilos de escaneo/audio:
                        // se encola al hilo de UI en vez de llamar a WebView2 directamente.
                        g_audioBridge.Initialize([](const std::wstring& json) {
                            PostJsonAlHiloUI(json);
                        });

                        if (!g_mpvBridge.Initialize(g_hwnd, [](const std::wstring& json) {
                                if (g_webview) {
                                    g_webview->PostWebMessageAsJson(json.c_str());
                                }
                            })) {
                            OutputDebugStringW(L"[main] MpvBridge::Initialize fallo\n");
                        } else {
                            OutputDebugStringW(L"[main] MpvBridge inicializado correctamente\n");
                        }

                        // Ventana flotante de stats, hija de la superficie de vídeo
                        if (g_mpvBridge.VideoHwnd()) {
                            if (g_statsWindow.Create(g_mpvBridge.VideoHwnd())) {
                                g_statsWindow.SetPositionCallback([](int x, int y) {
                                    // Avisar a JS para persistir la posición
                                    if (g_webview) {
                                        std::wstring js = L"if (typeof onStatsMoved==='function')"
                                                          L" onStatsMoved(" +
                                                          std::to_wstring(x) + L"," +
                                                          std::to_wstring(y) + L");";
                                        g_webview->ExecuteScript(js.c_str(), nullptr);
                                    }
                                });
                                OutputDebugStringW(L"[main] StatsWindow creada\n");
                            }
                        }

                        std::wstring ruta = ExeDir() + L"\\assets\\index.html";
                        std::wstring url = L"file:///" + ruta;
                        for (auto& c : url) if (c == L'\\') c = L'/';
                        g_webview->Navigate(url.c_str());

                        return S_OK;
                    }).Get());
            return S_OK;
        });

    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, userDataFolder.c_str(), nullptr, envHandler.Get());

    if (FAILED(hr)) {
        wchar_t buf[640];
        swprintf_s(buf,
            L"CreateCoreWebView2EnvironmentWithOptions fallo.\n\n"
            L"HRESULT: 0x%08X\n\n"
            L"Carpeta de datos: %s",
            (unsigned)hr, userDataFolder.c_str());
        MessageBoxW(nullptr, buf, L"Cats Mediaplayer", MB_ICONERROR);
        PostQuitMessage(1);
    }
}

// ============================================================
// wWinMain
// ============================================================
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    if (hrCom == RPC_E_CHANGED_MODE) {
        CoUninitialize();
        hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(hrCom)) {
            MessageBoxW(nullptr, L"No se pudo inicializar COM en modo STA.", L"Error", MB_ICONERROR);
            return 1;
        }
    } else if (FAILED(hrCom)) {
        wchar_t buf[256];
        swprintf_s(buf, L"CoInitializeEx fallo.\n\nHRESULT: 0x%08X", (unsigned)hrCom);
        MessageBoxW(nullptr, buf, L"Error", MB_ICONERROR);
        return 1;
    }

    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.lpszClassName = L"CatsMediaplayerWeb";
    wc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hIcon         = LoadIconW(hInstance, L"IDI_APPICON");
    wc.hIconSm       = LoadIconW(hInstance, L"IDI_APPICON");
    wc.hbrBackground = CreateSolidBrush(BG_COLOR);

    if (!RegisterClassExW(&wc)) {
        MessageBoxW(nullptr, L"No se pudo registrar la clase de ventana", L"Error", MB_ICONERROR);
        return 1;
    }

    UINT dpi = GetDpiForSystem();
    int w = MulDiv(1280, dpi, 96);
    int h = MulDiv(800, dpi, 96);

    g_hwnd = CreateWindowExW(
        0, wc.lpszClassName,
        L"Cats Mediaplayer",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, w, h,
        nullptr, nullptr, hInstance, nullptr);

    if (!g_hwnd) {
        MessageBoxW(nullptr, L"No se pudo crear la ventana", L"Error", MB_ICONERROR);
        return 1;
    }

    AplicarModoOscuroTitulo(g_hwnd);
    ShowWindow(g_hwnd, nCmdShow);
    UpdateWindow(g_hwnd);

    InicializarWebView(hInstance);

    MSG msg;
    while (GetMessage(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    g_statsWindow.Destroy();
    g_mpvBridge.Shutdown();
    g_audioBridge.ResetAudioSafe();

    // Liberar COM antes de desinicializar (los com_ptr hacen Release() en su destructor)
    g_webview.reset();
    g_controller.reset();

    if (SUCCEEDED(hrCom)) CoUninitialize();

    return (int)msg.wParam;
}