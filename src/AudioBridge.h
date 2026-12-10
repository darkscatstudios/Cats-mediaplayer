#pragma once

#include <string>
#include <memory>
#include <functional>
#include <thread>            // NUEVO
#include <atomic>
#include <fstream>
#include <cstdint>
#include "AudioEngine.h"
#include "AudioPlayer.h"

using SendToWebViewFn = std::function<void(const std::wstring& json)>;

class AudioBridge {
public:
    AudioBridge();
    ~AudioBridge();

    void Initialize(SendToWebViewFn sendFn);
    void HandleMessage(const std::wstring& json);
    void ResetAudioSafe();

    static std::wstring EscapeJsonW(const std::wstring& s);
    static std::wstring EscapeJsonA(const std::string& s);

private:
    void HandleConfigAudio(const std::wstring& json);
    void HandleListarDispositivos(const std::wstring& json);
    void HandleTestTone(const std::wstring& json);
    void HandleStop(const std::wstring& json);
    void HandleSetVolume(const std::wstring& json);
    void HandleSetAudioEq(const std::wstring& json);
    void HandleGetStatus(const std::wstring& json);

    void HandleOpenFile(const std::wstring& json);
    void HandlePause(const std::wstring& json);
    void HandleResume(const std::wstring& json);
    void HandleSeek(const std::wstring& json);

    void HandleAbrirCarpetaBiblioteca(const std::wstring& json);
    void HandleAbrirArchivosBiblioteca(const std::wstring& json);
    void HandleEscanearCarpeta(const std::wstring& json);

    void HandleAbrirCarpetaVideos(const std::wstring& json);
    void HandleEscanearCarpetaVideos(const std::wstring& json);

    void HandleStartVideoTransfer(const std::wstring& json);
    void HandleVideoChunk(const std::wstring& json);
    void HandleEndVideoTransfer(const std::wstring& json);

    void HandleSaveTrackTags(const std::wstring& json);

    // Estado de transferencia
    struct VideoTransfer {
        std::wstring tempPath;
        std::ofstream stream;
        int64_t bytesWritten = 0;
        int64_t totalBytes = 0;
        std::wstring originalName;
        bool active = false;
    };
    VideoTransfer m_transfer;

    // Estado del motor hacia el WebView
    void EnviarEstado();

    // Vigila si cambia el dispositivo predeterminado del sistema (auriculares
    // conectados, HDMI, etc.) y migra el stream sin reiniciar la app.
    void VigilarDispositivo();
    std::wstring m_lastDefaultDeviceId;

    // Timer de estado (thread propio)
    void StartStatusTimer();
    void StopStatusTimer();
    std::atomic<bool> m_statusRunning{false};
    std::thread m_statusThread;
    std::atomic<float> m_lastVolume{1.0f};   // último volumen enviado al motor

    static std::wstring GetJsonString(const std::wstring& json, const std::wstring& key);
    static int GetJsonInt(const std::wstring& json, const std::wstring& key, int def = 0);
    static bool GetJsonBool(const std::wstring& json, const std::wstring& key, bool def = false);
    static double GetJsonDouble(const std::wstring& json, const std::wstring& key, double def = 0.0);

    SendToWebViewFn m_send;
    AudioEngine m_engine;
    std::unique_ptr<AudioPlayer> m_player;
    std::thread m_configThread;    // NUEVO: thread de ApplyConfig, se une antes de destruir
};