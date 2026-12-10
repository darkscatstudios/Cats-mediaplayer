#pragma once

#include <windows.h>
#include <shellapi.h>   // HDROP (WIN32_LEAN_AND_MEAN lo excluye de windows.h)

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Forward declarations para no incluir los headers de mpv aquí
struct mpv_handle;
struct mpv_event;
struct mpv_node;

// IMPORTANTE: esta callback se invoca SIEMPRE en el hilo de UI (el que llamó a
// Initialize), así que es seguro llamar a webview->PostWebMessageAsJson dentro.
using SendToWebViewFn = std::function<void(const std::wstring& json)>;

class MpvBridge {
public:
    MpvBridge();
    ~MpvBridge();

    MpvBridge(const MpvBridge&) = delete;
    MpvBridge& operator=(const MpvBridge&) = delete;

    // Llamar desde el hilo de UI (crea ventanas). parentHwnd = ventana principal.
    bool Initialize(HWND parentHwnd, SendToWebViewFn sendFn);

    // Llamar desde el hilo de UI (destruye ventanas).
    void Shutdown();

    // === Reproducción ===
    bool Play(const std::wstring& url);   // ruta local, smb://, http://, etc.
    void Pause();
    void Resume();
    void TogglePause();
    void Stop();
    void Seek(double seconds);            // posición absoluta en segundos
    void SetVolume(double volume);        // 0.0 a 1.0

    // === Control avanzado ===
    void SkipSeconds(double sec);         // salta ±sec (relativo)
    void SetSpeed(double speed);          // 1.0 = normal
    void TakeScreenshot(const std::wstring& outputDir);  // genera PNG con timestamp
    void LoadSubtitle(const std::wstring& filePath);
    void SetABLoop(double a, double b);   // activa loop A-B
    void ClearABLoop();                   // desactiva loop A-B

    // === Pistas (audio / subtítulos) ===
    void SetAudioTrack(int id);      // -1=auto, 0=off, >0=id específico
    void SetSubtitleTrack(int id);

    // === Filtros (vf/af) y subtítulos ===
    void SetVideoFilters(double brightness, double contrast, double saturation,
                         const std::wstring& preset);
    // Cadena 'af' completa de mpv (EQ 10 bandas + preamp), ya construida por la UI. "" = sin filtros.
    void SetAudioFilter(const std::wstring& af);
    void SetSubConfig(double delay, int scale, int pos);

    // === Superficie de vídeo (HWND hijo) ===
    // Los bounds son en PÍXELES FÍSICOS relativos al área cliente del padre.
    // Si vienen de JS (getBoundingClientRect) multiplicar antes por devicePixelRatio.
    void ShowSurface();
    void HideSurface();
    void SetSurfaceBounds(int x, int y, int w, int h);

    // === Audio ===
    void SetAudioExclusive(bool exclusive);
    void SetAudioDevice(const std::wstring& deviceId);

    // === Configuración de vídeo (secciones de Ajustes) ===
    struct VideoConfig {
        std::string hwdec        = "auto-safe";
        std::string scale        = "ewa_lanczossharp";
        std::string toneMapping  = "bt.2390";
        std::string videoSync    = "audio";
        std::string subAuto      = "fuzzy";
        bool        deband       = true;
        bool        interpolation = false;
        bool        preservePitch = true;
    };
    void ApplyVideoConfig(const VideoConfig& cfg);

    // === Info (seguro desde cualquier hilo) ===
    bool IsPlaying() const { return m_playing.load(); }
    double Position() const { return m_position.load(); }
    double Duration() const { return m_duration.load(); }

    HWND VideoHwnd() const { return m_hwndVideo; }

    // Archivo soltado sobre la superficie de vídeo (hilo de UI). Avisa a JS con la ruta.
    void OnDropFiles(HDROP drop);

private:
    static constexpr UINT WM_MPV_FLUSH = WM_APP + 0x0C01;

    static void RegisterClasses();
    static LRESULT CALLBACK MsgWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void EventLoop();                         // hilo de eventos de mpv
    void HandleMpvEvent(mpv_event* ev);       // corre en el hilo de eventos
    void SendPosition(bool force);
    void UpdateVideoSize();                   // lee video-params/w,h y avisa si cambian
    void SendStats(bool force);               // envía métricas (FPS, bitrate, drops, cache...) a JS
    void PostTrackListJson(mpv_node* node);

    void Post(std::wstring json);             // cualquier hilo → encola
    void Flush();                             // hilo UI → entrega a JS

    // Estado
    HWND m_parentHwnd = nullptr;
    HWND m_hwndVideo = nullptr;
    HWND m_hwndMsg = nullptr;                 // ventana solo-mensajes (marshal a UI)
    mpv_handle* m_mpv = nullptr;

    std::thread m_eventThread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_playing{false};
    std::atomic<bool> m_paused{false};
    std::atomic<double> m_position{0.0};
    std::atomic<double> m_duration{0.0};
    std::atomic<int> m_videoW{0};
    std::atomic<int> m_videoH{0};

    // Solo tocado desde el hilo de eventos
    std::chrono::steady_clock::time_point m_lastPosSent{};
    int m_postedW = -1;                       // último tamaño enviado a JS (-1 = ninguno)
    int m_postedH = -1;
    std::wstring m_lastTitle;                 // último media-title notificado

    // Cola hacia el hilo de UI
    std::mutex m_queueMutex;
    std::vector<std::wstring> m_queue;
    std::atomic<bool> m_flushPending{false};

    SendToWebViewFn m_send;                   // solo se usa en el hilo de UI

    // Solo hilo de UI
    bool m_visible = false;
    int m_bounds[4] = {0, 0, 0, 0};           // x, y, w, h
};