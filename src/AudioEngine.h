#pragma once

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <functional>
#include <cstring>
#include <chrono>
#include "Biquad.h"

enum class OutputMode {
    WasapiShared = 0,
    WasapiExclusive,
    Asio,
    DirectSound,
};

struct AudioConfig {
    OutputMode mode = OutputMode::WasapiShared;
    std::wstring deviceId;
    int sampleRate = 48000;
    int bitDepth = 24;
    int bufferPreset = 2;
    bool bitPerfect = false;
    bool exclusive = false;
};

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
};

struct AudioConfigResult {
    bool ok = false;
    int sampleRate = 0;
    int bitDepth = 0;
    int channels = 0;
    std::wstring deviceName;
    std::wstring deviceId;
    std::wstring mode;
    bool bitPerfect = false;
    std::wstring error;
};

// ============================================================
// Ring buffer SPSC (single-producer single-consumer) para PCM float32.
// Sin mutex durante operación: solo atómicos y memcpy en bloque.
// El productor es AudioPlayer::DecodeLoop, el consumidor es AudioEngine::RenderLoop.
// ============================================================
class PcmRingBuffer {
public:
    // (Re)dimensiona el buffer. NO thread-safe: llamar solo con productor y
    // consumidor parados (apertura del stream). Nunca encoge y, como se reserva
    // siempre la capacidad máxima, en la práctica sólo asigna la primera vez.
    void EnsureCapacity(size_t sizeSamples) {
        if (sizeSamples < 2) sizeSamples = 2;
        if (m_data.size() >= sizeSamples) return;
        m_data.assign(sizeSamples, 0.0f);
        m_read.store(0, std::memory_order_relaxed);
        m_write.store(0, std::memory_order_relaxed);
    }

    // Descarta lo pendiente SIN reasignar memoria: mueve el índice de lectura al
    // de escritura. Se puede llamar desde el productor o desde el hilo de control;
    // como mucho el consumidor lee un bloque que ya iba a descartarse.
    void DropAll() {
        const size_t w = m_write.load(std::memory_order_acquire);
        m_read.store(w, std::memory_order_release);
    }

    size_t Capacity() const { return m_data.size(); }

    // Nº de samples actualmente en el buffer (estimación thread-safe)
    size_t Count() const {
        size_t w = m_write.load(std::memory_order_acquire);
        size_t r = m_read.load(std::memory_order_acquire);
        size_t cap = m_data.size();
        return (w >= r) ? (w - r) : (cap - r + w);
    }

    // Espacio libre (deja 1 sample sin usar para distinguir lleno/vacío)
    size_t Free() const {
        size_t cap = m_data.size();
        size_t c = Count();
        return (c >= cap) ? 0 : (cap - 1 - c);
    }

    // Escribe N samples desde el productor. Devuelve cuántos caben.
    size_t Write(const float* data, size_t count) {
        if (count == 0) return 0;
        size_t cap = m_data.size();
        if (cap < 2) return 0;   // aún sin EnsureCapacity()
        size_t w = m_write.load(std::memory_order_relaxed);
        size_t r = m_read.load(std::memory_order_acquire);

        size_t used = (w >= r) ? (w - r) : (cap - r + w);
        size_t freeSamples = cap - 1 - used;
        if (count > freeSamples) count = freeSamples;
        if (count == 0) return 0;

        size_t first = (std::min)(count, cap - w);
        std::memcpy(&m_data[w], data, first * sizeof(float));
        if (count > first) {
            std::memcpy(&m_data[0], data + first, (count - first) * sizeof(float));
        }
        m_write.store((w + count) % cap, std::memory_order_release);
        return count;
    }

    // Lee N samples por el consumidor. Devuelve cuántos había.
    size_t Read(float* out, size_t count) {
        if (count == 0) return 0;
        size_t cap = m_data.size();
        if (cap < 2) return 0;   // aún sin EnsureCapacity()
        size_t r = m_read.load(std::memory_order_relaxed);
        size_t w = m_write.load(std::memory_order_acquire);

        size_t used = (w >= r) ? (w - r) : (cap - r + w);
        if (count > used) count = used;
        if (count == 0) return 0;

        size_t first = (std::min)(count, cap - r);
        std::memcpy(out, &m_data[r], first * sizeof(float));
        if (count > first) {
            std::memcpy(out + first, &m_data[0], (count - first) * sizeof(float));
        }
        m_read.store((r + count) % cap, std::memory_order_release);
        return count;
    }

private:
    std::vector<float>      m_data;
    std::atomic<size_t>     m_read{0};
    std::atomic<size_t>     m_write{0};
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    static std::vector<AudioDeviceInfo> EnumerateDevices();

    // ID del endpoint de reproducción predeterminado ahora mismo ("" si no hay).
    // Barato: no enumera todos los dispositivos ni abre propiedades.
    static std::wstring DefaultDeviceId();

    AudioConfigResult ApplyConfig(const AudioConfig& cfg);
    const AudioConfig& GetConfig() const { return m_config; }

    bool IsRunning() const { return m_running.load(); }

    void Stop();
    void Pause();
    void Resume();
    void SetVolume(float v);

    void PlayTestTone(float frequencyHz, float durationSec);

    // Ecualizador de 10 bandas + preamp (31 Hz ... 16 kHz). Thread-safe: se puede
    // llamar desde el hilo de mensajes con el audio sonando; los cambios los
    // recoge el RenderLoop en el siguiente buffer (sin retraso por el ring buffer).
    // gains: hasta 10 valores en dB (los que falten = 0). preampDB en dB.
    void SetEQ(bool enabled, const std::vector<float>& gains, float preampDB);

    // Se invoca (desde el hilo de render) cuando el stream de WASAPI falla:
    // dispositivo desconectado, formato revocado, endpoint inválido...
    // El motor se marca como parado; la siguiente reproducción lo reabre.
    void SetStreamLostCallback(std::function<void()> cb) { m_onStreamLost = std::move(cb); }

    // Espectro: callback con 64 bandas normalizadas 0..1.
    // Se invoca desde el hilo del RenderLoop cada ~50 ms.
    // Pasar nullptr para desactivar el análisis.
    void SetSpectrumCallback(std::function<void(const std::vector<float>&)> cb) {
        m_spectrumCallback = std::move(cb);
    }

    // Ring buffer para PCM de AudioPlayer (float32 interleaved)
    // sourceChannels = canales reales del bloque. Debe coincidir con el formato del
    // dispositivo; si no, el bloque se descarta (nunca se mezclan strides distintos).
    void PushPCM(const float* samples, int frameCount, int sourceChannels);
    void ClearPCM();
    int  QueuedFrames();
    double PlayedSeconds() const;

    struct Stats {
        int sampleRate = 0;
        int bitDepth = 0;
        int channels = 0;
        int bufferFrames = 0;
        double bufferMs = 0;
        std::wstring deviceName;
        std::wstring mode;
        bool bitPerfect = false;
        bool running = false;
    };
    Stats GetStats() const;

private:
    bool InitCom();
    void ShutdownCom();

    bool OpenStream();
    void CloseStream();
    void RenderLoop();
    void HandleStreamFailure(long hr, const char* donde);

    static WAVEFORMATEXTENSIBLE MakeFormat(int sampleRate, int channels, int bitDepth);
    bool NegotiateExclusiveFormat(int preferredRate, int preferredDepth, int channels,
                                  WAVEFORMATEXTENSIBLE& outFormat);

    AudioConfig m_config;
    std::mutex m_configMutex;

    IMMDeviceEnumerator* m_enumerator = nullptr;
    IMMDevice* m_device = nullptr;
    IAudioClient* m_audioClient = nullptr;
    IAudioRenderClient* m_renderClient = nullptr;
    HANDLE m_audioEvent = nullptr;

    WAVEFORMATEXTENSIBLE m_format = {};
    UINT32 m_bufferFrames = 0;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};
    std::thread m_renderThread;

    std::atomic<float> m_volume{1.0f};

    std::atomic<bool> m_playingTone{false};
    std::atomic<float> m_toneFreq{440.0f};
    std::atomic<double> m_toneEndTime{0.0};
    double m_phase = 0.0;

    // Ring buffer de samples float32 interleaved (SPSC, sin locks en operación)
    PcmRingBuffer           m_pcmRing;
    std::atomic<long long>  m_playedFrames{0};
    static constexpr size_t kMaxQueuedFrames = 96000 * 4;  // 4 s a 96 kHz
    static constexpr size_t kMaxChannels = 8;              // capacidad fija del ring

    // Buffer temporal para convertir PCM del ring buffer (evita allocations por iteración)
    std::vector<float> m_scratch;

    // ─── Ecualizador ───
    static constexpr int kEQ_BANDS  = 10;
    static constexpr int kEQ_MAX_CH = 8;

    // Petición del hilo de mensajes (protegida por m_eqMutex)
    std::mutex   m_eqMutex;
    bool         m_eqReqEnabled = false;
    float        m_eqReqGains[kEQ_BANDS] = {};
    float        m_eqReqPreampLin = 1.0f;
    std::atomic<bool> m_eqDirty{false};          // hay cambios que recoger
    std::atomic<bool> m_eqResetRequested{false}; // limpiar estado de filtros (cambio de pista)

    // Estado propio del RenderLoop (solo se toca desde ese hilo)
    Biquad m_eqFilters[kEQ_MAX_CH][kEQ_BANDS];
    bool   m_eqBandActive[kEQ_BANDS] = {};
    bool   m_eqEnabled = false;
    float  m_eqPreampLin = 1.0f;

    void UpdateEqCoefficients();
    void ProcessEQ(float* buf, size_t frames, int channels);

    std::wstring m_deviceName;
    std::wstring m_deviceId;
    std::wstring m_modeStr;
    bool m_bitPerfect = false;
    bool m_comInitialized = false;
    std::function<void()> m_onStreamLost;

    // ─── Análisis de espectro ───
    void AnalyzeSpectrum();
    void FFT(float* real, float* imag, int n);

    std::function<void(const std::vector<float>&)> m_spectrumCallback;

    static constexpr size_t kAnalysisSize = 1024;
    std::vector<float> m_analysisWindow;
    size_t m_analysisWritePos = 0;
    std::chrono::steady_clock::time_point m_lastAnalysisTime{};
    std::vector<float> m_fftReal;
    std::vector<float> m_fftImag;
    std::vector<float> m_spectrumBands;
    std::vector<float> m_spectrumSmoothed;
};