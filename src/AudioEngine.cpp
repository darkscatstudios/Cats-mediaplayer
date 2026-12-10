#include "AudioEngine.h"

#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <mmreg.h>
#include <ks.h>
#include <cmath>
#include <chrono>
#include <algorithm>
#include <cstring>
#include <cwchar>
#include <string>

#pragma comment(lib, "ole32.lib")

// ============================================================
// Constructor / Destructor
// ============================================================
AudioEngine::AudioEngine() {
    // No inicializamos COM aquí (WebView2 necesita STA en el hilo principal)

    // Buffers del análisis de espectro
    m_analysisWindow.assign(kAnalysisSize, 0.0f);
    m_fftReal.assign(kAnalysisSize, 0.0f);
    m_fftImag.assign(kAnalysisSize, 0.0f);
    m_spectrumBands.assign(64, 0.0f);
    m_spectrumSmoothed.assign(64, 0.0f);
}

AudioEngine::~AudioEngine() {
    Stop();
    CloseStream();
}

bool AudioEngine::InitCom() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (hr == RPC_E_CHANGED_MODE) return false;
    return SUCCEEDED(hr);
}

void AudioEngine::ShutdownCom() {}

// ============================================================
// Enumeración de dispositivos
// ============================================================
std::vector<AudioDeviceInfo> AudioEngine::EnumerateDevices() {
    std::vector<AudioDeviceInfo> result;

    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                  CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                  (void**)&enumerator);
    if (FAILED(hr) || !enumerator) return result;

    std::wstring defaultId;
    {
        IMMDevice* defDev = nullptr;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev)) && defDev) {
            LPWSTR id = nullptr;
            if (SUCCEEDED(defDev->GetId(&id)) && id) {
                defaultId = id;
                CoTaskMemFree(id);
            }
            defDev->Release();
        }
    }

    IMMDeviceCollection* collection = nullptr;
    hr = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection);
    if (SUCCEEDED(hr) && collection) {
        UINT count = 0;
        collection->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* dev = nullptr;
            if (FAILED(collection->Item(i, &dev)) || !dev) continue;

            AudioDeviceInfo info;

            LPWSTR id = nullptr;
            if (SUCCEEDED(dev->GetId(&id)) && id) {
                info.id = id;
                CoTaskMemFree(id);
            }

            IPropertyStore* props = nullptr;
            if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
                PROPVARIANT pv;
                PropVariantInit(&pv);
                if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR) {
                    info.name = pv.pwszVal;
                }
                PropVariantClear(&pv);
                props->Release();
            }

            info.isDefault = (info.id == defaultId);
            result.push_back(std::move(info));
            dev->Release();
        }
        collection->Release();
    }

    enumerator->Release();
    return result;
}

// ============================================================
// Endpoint predeterminado actual (sólo el ID)
// ============================================================
std::wstring AudioEngine::DefaultDeviceId() {
    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                  CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                  (void**)&enumerator);
    if (FAILED(hr) || !enumerator) return {};

    std::wstring id;
    IMMDevice* dev = nullptr;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) && dev) {
        LPWSTR raw = nullptr;
        if (SUCCEEDED(dev->GetId(&raw)) && raw) {
            id = raw;
            CoTaskMemFree(raw);
        }
        dev->Release();
    }
    enumerator->Release();
    return id;
}

// ============================================================
// Formato WAVEFORMATEXTENSIBLE
// ============================================================
WAVEFORMATEXTENSIBLE AudioEngine::MakeFormat(int sampleRate, int channels, int bitDepth) {
    WAVEFORMATEXTENSIBLE wfx = {};
    wfx.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wfx.Format.nChannels = (WORD)channels;
    wfx.Format.nSamplesPerSec = (DWORD)sampleRate;
    wfx.Format.wBitsPerSample = (WORD)bitDepth;
    wfx.Format.nBlockAlign = (WORD)(channels * bitDepth / 8);
    wfx.Format.nAvgBytesPerSec = wfx.Format.nSamplesPerSec * wfx.Format.nBlockAlign;
    wfx.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wfx.Samples.wValidBitsPerSample = (WORD)bitDepth;
    wfx.dwChannelMask = (channels == 2) ? (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT)
                                        : KSAUDIO_SPEAKER_DIRECTOUT;
    wfx.SubFormat = (bitDepth == 32) ? KSDATAFORMAT_SUBTYPE_IEEE_FLOAT
                                     : KSDATAFORMAT_SUBTYPE_PCM;
    return wfx;
}

// ============================================================
// Aplicar configuración
// ============================================================
AudioConfigResult AudioEngine::ApplyConfig(const AudioConfig& cfg) {
    std::lock_guard<std::mutex> lock(m_configMutex);

    AudioConfigResult res;
    m_config = cfg;

    CloseStream();

    if (!OpenStream()) {
        AudioConfig safeCfg;
        safeCfg.mode = OutputMode::WasapiShared;
        safeCfg.deviceId = L"";
        safeCfg.sampleRate = 48000;
        safeCfg.bitDepth = 24;
        safeCfg.bufferPreset = 2;
        safeCfg.bitPerfect = false;
        safeCfg.exclusive = false;
        m_config = safeCfg;

        if (!OpenStream()) {
            res.ok = false;
            res.error = L"No se pudo abrir ningún stream de audio";
            return res;
        }
    }

    res.ok = true;
    res.sampleRate = m_format.Format.nSamplesPerSec;
    res.bitDepth = m_format.Format.wBitsPerSample;
    res.channels = m_format.Format.nChannels;
    res.deviceName = m_deviceName;
    res.deviceId = m_deviceId;
    res.mode = m_modeStr;
    res.bitPerfect = m_bitPerfect;
    return res;
}

// ============================================================
// Abrir stream
// ============================================================
bool AudioEngine::OpenStream() {
    if (!m_enumerator) {
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                      CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                      (void**)&m_enumerator);
        if (FAILED(hr)) return false;
    }

    if (m_config.deviceId.empty()) {
        HRESULT hr = m_enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &m_device);
        if (FAILED(hr)) return false;
    } else {
        HRESULT hr = m_enumerator->GetDevice(m_config.deviceId.c_str(), &m_device);
        if (FAILED(hr)) {
            // El dispositivo guardado ya no existe (desconectado/deshabilitado tras
            // un cambio de salida): caer al predeterminado en vez de fallar la apertura.
            OutputDebugStringW(L"[AudioEngine] Dispositivo configurado no disponible -> predeterminado\n");
            hr = m_enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &m_device);
            if (FAILED(hr)) return false;
        }
    }

    {
        IPropertyStore* props = nullptr;
        if (SUCCEEDED(m_device->OpenPropertyStore(STGM_READ, &props)) && props) {
            PROPVARIANT pv;
            PropVariantInit(&pv);
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR) {
                m_deviceName = pv.pwszVal;
            }
            PropVariantClear(&pv);
            props->Release();
        }
        LPWSTR id = nullptr;
        if (SUCCEEDED(m_device->GetId(&id)) && id) {
            m_deviceId = id;
            CoTaskMemFree(id);
        }
    }

    HRESULT hr = m_device->Activate(__uuidof(IAudioClient), CLSCTX_ALL,
                                    nullptr, (void**)&m_audioClient);
    if (FAILED(hr)) return false;

    const int channels = 2;
    const int desiredRate = m_config.sampleRate > 0 ? m_config.sampleRate : 48000;
    const int desiredDepth = m_config.bitDepth > 0 ? m_config.bitDepth : 24;

    bool useExclusive = (m_config.mode == OutputMode::WasapiExclusive) || m_config.exclusive;

    WAVEFORMATEXTENSIBLE fmt = {};

    if (useExclusive) {
        if (!NegotiateExclusiveFormat(desiredRate, desiredDepth, channels, fmt)) {
            useExclusive = false;
        }
    }

    if (!useExclusive) {
        WAVEFORMATEX* mix = nullptr;
        hr = m_audioClient->GetMixFormat(&mix);
        if (FAILED(hr)) return false;
        memcpy(&fmt, mix, mix->cbSize + sizeof(WAVEFORMATEX));
        CoTaskMemFree(mix);
    }

    m_format = fmt;

    // Capacidad FIJA máxima: se reserva una sola vez y no vuelve a reasignarse.
    // Así el productor nunca escribe sobre memoria liberada al cambiar el formato.
    m_pcmRing.EnsureCapacity(kMaxQueuedFrames * kMaxChannels);
    m_pcmRing.DropAll();
    // El EQ depende de la frecuencia de muestreo: recalcular al abrir el stream
    m_eqDirty.store(true);
    m_eqResetRequested.store(true);

    REFERENCE_TIME defaultPeriod = 0, minPeriod = 0;
    m_audioClient->GetDevicePeriod(&defaultPeriod, &minPeriod);

    REFERENCE_TIME bufferDuration;
    switch (m_config.bufferPreset) {
        case 0: bufferDuration = minPeriod; break;
        case 1: bufferDuration = minPeriod * 2; break;
        case 2: bufferDuration = defaultPeriod; break;
        case 3: bufferDuration = defaultPeriod * 4; break;
        default: bufferDuration = defaultPeriod;
    }
    if (bufferDuration < 100000) bufferDuration = 100000;

    DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
    if (useExclusive) flags |= AUDCLNT_STREAMFLAGS_NOPERSIST;

    AUDCLNT_SHAREMODE shareMode = useExclusive ? AUDCLNT_SHAREMODE_EXCLUSIVE
                                               : AUDCLNT_SHAREMODE_SHARED;

    hr = m_audioClient->Initialize(shareMode, flags, bufferDuration,
                                   useExclusive ? bufferDuration : 0,
                                   (WAVEFORMATEX*)&m_format, nullptr);
    if (FAILED(hr)) {
        if (useExclusive) {
            m_audioClient->Release();
            m_audioClient = nullptr;
            m_device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&m_audioClient);

            WAVEFORMATEX* mix = nullptr;
            if (SUCCEEDED(m_audioClient->GetMixFormat(&mix))) {
                memcpy(&m_format, mix, mix->cbSize + sizeof(WAVEFORMATEX));
                CoTaskMemFree(mix);
            }
            hr = m_audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                           AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                           bufferDuration, 0,
                                           (WAVEFORMATEX*)&m_format, nullptr);
            if (FAILED(hr)) return false;
            useExclusive = false;
        } else {
            return false;
        }
    }

    m_audioEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    if (!m_audioEvent) return false;
    hr = m_audioClient->SetEventHandle(m_audioEvent);
    if (FAILED(hr)) return false;

    hr = m_audioClient->GetBufferSize(&m_bufferFrames);
    if (FAILED(hr)) return false;

    hr = m_audioClient->GetService(__uuidof(IAudioRenderClient), (void**)&m_renderClient);
    if (FAILED(hr)) return false;

    BYTE* pData = nullptr;
    if (SUCCEEDED(m_renderClient->GetBuffer(m_bufferFrames, &pData))) {
        m_renderClient->ReleaseBuffer(m_bufferFrames, AUDCLNT_BUFFERFLAGS_SILENT);
    }

    // --- CRITICO: arrancar el stream de WASAPI ---
    // Sin Start() el evento nunca se señaliza y el RenderLoop no consume nada.
    // Este era el bug que impedia que la musica sonara por el motor nativo.
    m_running.store(true);
    m_paused.store(false);

    hr = m_audioClient->Start();
    {
        wchar_t buf[96];
        swprintf_s(buf, L"[AudioEngine] Start() HRESULT=0x%08X\n", (unsigned)hr);
        OutputDebugStringW(buf);
    }
    if (FAILED(hr)) {
        OutputDebugStringW(L"[AudioEngine] AVISO: Start() fallo, liberando\n");
        m_running.store(false);
        CloseStream();
        return false;
    }

    m_renderThread = std::thread(&AudioEngine::RenderLoop, this);

    m_modeStr = useExclusive ? L"wasapi-exclusive" : L"wasapi-shared";
    m_bitPerfect = useExclusive && m_config.bitPerfect;

    return true;
}

bool AudioEngine::NegotiateExclusiveFormat(int preferredRate, int preferredDepth, int channels,
                                           WAVEFORMATEXTENSIBLE& outFormat) {
    struct Candidate { int rate; int depth; };
    std::vector<Candidate> candidates;
    candidates.push_back({ preferredRate, preferredDepth });
    if (preferredRate > 48000) candidates.push_back({ 48000, preferredDepth });
    if (preferredRate > 44100) candidates.push_back({ 44100, preferredDepth });
    if (preferredDepth > 24)   candidates.push_back({ 48000, 24 });
    candidates.push_back({ 48000, 16 });
    candidates.push_back({ 44100, 16 });

    for (auto& c : candidates) {
        WAVEFORMATEXTENSIBLE fmt = MakeFormat(c.rate, channels, c.depth);
        WAVEFORMATEX* closest = nullptr;
        HRESULT hr = m_audioClient->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                                      (WAVEFORMATEX*)&fmt,
                                                      &closest);
        if (closest) CoTaskMemFree(closest);
        if (hr == S_OK) { outFormat = fmt; return true; }
    }
    return false;
}

void AudioEngine::CloseStream() {
    OutputDebugStringW(L"[AudioEngine] CloseStream() inicio\n");
    m_running.store(false);
    // Despertar el RenderLoop por si esta esperando el evento (evita esperar hasta 2 s en el join)
    if (m_audioEvent) SetEvent(m_audioEvent);
    if (m_renderThread.joinable()) {
        m_renderThread.join();
        OutputDebugStringW(L"[AudioEngine] RenderLoop joined\n");
    }

    if (m_audioClient) m_audioClient->Stop();
    if (m_renderClient) { m_renderClient->Release(); m_renderClient = nullptr; }
    if (m_audioClient) { m_audioClient->Release(); m_audioClient = nullptr; }
    if (m_audioEvent) { CloseHandle(m_audioEvent); m_audioEvent = nullptr; }
    if (m_device) { m_device->Release(); m_device = nullptr; }
    // El enumerador también es un objeto COM de apartamento: se libera aquí para que
    // la siguiente apertura lo cree en el hilo que llama (configAudio vs. hilo de UI).
    if (m_enumerator) { m_enumerator->Release(); m_enumerator = nullptr; }
    OutputDebugStringW(L"[AudioEngine] CloseStream() OK\n");
}

// ============================================================
// Fallo del stream: el endpoint desapareció o el formato se revocó.
// Corre en el hilo de render; deja el motor parado y avisa a la UI para que
// no siga mostrando "reproduciendo" sin sonido.
// ============================================================
void AudioEngine::HandleStreamFailure(long hr, const char* donde) {
    wchar_t buf[256];
    swprintf_s(buf, L"[AudioEngine] Stream perdido en %hs: HRESULT=0x%08X%s\n",
               donde, (unsigned)hr,
               (hr == AUDCLNT_E_DEVICE_INVALIDATED) ? L" (dispositivo desconectado)" : L"");
    OutputDebugStringW(buf);

    // Primero el estado, después el aviso: cuando el bridge reaccione,
    // IsRunning() ya es coherente.
    m_running.store(false);

    // Soltar el endpoint cuanto antes (AUDCLNT_E_NOT_STARTED es inofensivo aquí);
    // en modo exclusivo el dispositivo queda libre para otras apps.
    if (m_audioClient) m_audioClient->Stop();

    if (m_onStreamLost) {
        try { m_onStreamLost(); } catch (...) {}
    }
}

void AudioEngine::RenderLoop() {
    OutputDebugStringW(L"[AudioEngine] RenderLoop START\n");

    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool weInitializedCom = SUCCEEDED(hrCom);

    auto startTime = std::chrono::steady_clock::now();
    int iteraciones = 0;
    int writes = 0;

    while (m_running.load()) {
        DWORD waitResult = WaitForSingleObject(m_audioEvent, 2000);
        iteraciones++;

        if (iteraciones == 1) {
            OutputDebugStringW((L"[AudioEngine] Primera espera: WAIT=" +
                                std::to_wstring(waitResult) + L"\n").c_str());
        }

        if (waitResult != WAIT_OBJECT_0) {
            if (!m_running.load()) break;
            // Un timeout con event-callback NO es normal. Si además el cliente ya no
            // responde, el endpoint desapareció (auriculares fuera, dispositivo
            // deshabilitado): hay que parar y avisar, no reintentar en bucle.
            UINT32 padProbe = 0;
            HRESULT hrProbe = m_audioClient ? m_audioClient->GetCurrentPadding(&padProbe)
                                            : E_POINTER;
            if (FAILED(hrProbe)) {
                HandleStreamFailure(hrProbe, "timeout/GetCurrentPadding");
                break;
            }
            OutputDebugStringW(L"[AudioEngine] AVISO: Timeout esperando evento\n");
            continue;
        }

        UINT32 padding = 0;
        HRESULT hrLoop = m_audioClient->GetCurrentPadding(&padding);
        if (FAILED(hrLoop)) { HandleStreamFailure(hrLoop, "GetCurrentPadding"); break; }
        UINT32 availableFrames = m_bufferFrames - padding;
        if (availableFrames == 0) continue;

        BYTE* pData = nullptr;
        hrLoop = m_renderClient->GetBuffer(availableFrames, &pData);
        if (FAILED(hrLoop)) { HandleStreamFailure(hrLoop, "GetBuffer"); break; }

        if (m_paused.load()) {
            m_renderClient->ReleaseBuffer(availableFrames, AUDCLNT_BUFFERFLAGS_SILENT);
            continue;
        }

        const int channels = m_format.Format.nChannels;
        const int bps = m_format.Format.wBitsPerSample / 8;
        const float vol = m_volume.load();

        // PRIORIDAD 1: PCM del ring buffer
        {
            size_t disponible = m_pcmRing.Count();
            if (disponible > 0) {
                size_t samplesToRead = (std::min)(disponible,
                                                  (size_t)availableFrames * channels);
                samplesToRead = (samplesToRead / channels) * channels;   // múltiplo de canales

                // Buffer temporal para el read en bloque (evita mantener el lock del
                // productor mientras convertimos). Se reusa entre iteraciones.
                if (m_scratch.size() < samplesToRead) m_scratch.resize(samplesToRead);
                size_t read = m_pcmRing.Read(m_scratch.data(), samplesToRead);
                size_t framesRead = read / channels;

                // Ecualizador (en el hilo de render: los cambios suenan al instante)
                ProcessEQ(m_scratch.data(), framesRead, channels);

                // Convertir float → formato del dispositivo (int16/int24/float)
                for (size_t i = 0; i < framesRead; ++i) {
                    for (int c = 0; c < channels; ++c) {
                        float sample = m_scratch[i * channels + c] * vol;

                        // Alimentar la ventana de análisis (mono, canal izquierdo)
                        if (m_spectrumCallback && c == 0) {
                            m_analysisWindow[m_analysisWritePos] = sample;
                            m_analysisWritePos = (m_analysisWritePos + 1) % kAnalysisSize;
                        }

                        // El EQ/preamp pueden superar 0 dBFS: sin clamp, la conversión
                        // a entero desbordaría y sonaría a distorsión violenta.
                        if (sample > 1.0f) sample = 1.0f;
                        else if (sample < -1.0f) sample = -1.0f;

                        BYTE* dst = pData + (i * channels + c) * bps;
                        if (bps == 2) {
                            int16_t v = (int16_t)(sample * 32767.0f);
                            memcpy(dst, &v, 2);
                        } else if (bps == 3) {
                            int32_t v = (int32_t)(sample * 8388607.0f);
                            dst[0] = (v) & 0xFF;
                            dst[1] = (v >> 8) & 0xFF;
                            dst[2] = (v >> 16) & 0xFF;
                        } else if (bps == 4) {
                            memcpy(dst, &sample, 4);
                        }
                    }
                }

                // Rellenar con silencio lo que no se ha cubierto
                if (framesRead < availableFrames) {
                    BYTE* dstRest = pData + framesRead * channels * bps;
                    size_t restBytes = (availableFrames - framesRead) * channels * bps;
                    memset(dstRest, 0, restBytes);
                }

                m_playedFrames.fetch_add((long long)framesRead);
                m_renderClient->ReleaseBuffer(availableFrames, 0);
                writes++;
                if (writes == 1) {
                    OutputDebugStringW((L"[AudioEngine] OK Primer buffer escrito: " +
                                        std::to_wstring(framesRead) + L" frames\n").c_str());
                }

                // Análisis periódico (~cada 50 ms)
                if (m_spectrumCallback) {
                    auto now = std::chrono::steady_clock::now();
                    if (now - m_lastAnalysisTime > std::chrono::milliseconds(50)) {
                        m_lastAnalysisTime = now;
                        AnalyzeSpectrum();
                    }
                }

                continue;
            }
        }

        // PRIORIDAD 2: tono de prueba
        if (m_playingTone.load()) {
            auto now = std::chrono::steady_clock::now();
            double elapsed = std::chrono::duration<double>(now - startTime).count();
            if (elapsed >= m_toneEndTime.load()) {
                m_playingTone.store(false);
            } else {
                const double sr = m_format.Format.nSamplesPerSec;
                const double freq = m_toneFreq.load();
                for (UINT32 i = 0; i < availableFrames; ++i) {
                    float sample = (float)(std::sin(m_phase) * 0.25 * vol);
                    m_phase += 2.0 * 3.14159265358979 * freq / sr;
                    if (m_phase > 2.0 * 3.14159265358979) m_phase -= 2.0 * 3.14159265358979;
                    for (int c = 0; c < channels; ++c) {
                        BYTE* dst = pData + (i * channels + c) * bps;
                        if (bps == 2) {
                            int16_t v = (int16_t)(sample * 32767.0f);
                            memcpy(dst, &v, 2);
                        } else if (bps == 3) {
                            int32_t v = (int32_t)(sample * 8388607.0f);
                            dst[0] = (v) & 0xFF;
                            dst[1] = (v >> 8) & 0xFF;
                            dst[2] = (v >> 16) & 0xFF;
                        } else if (bps == 4) {
                            memcpy(dst, &sample, 4);
                        }
                    }
                }
                m_renderClient->ReleaseBuffer(availableFrames, 0);
                continue;
            }
        }

        m_renderClient->ReleaseBuffer(availableFrames, AUDCLNT_BUFFERFLAGS_SILENT);
    }

    if (weInitializedCom) CoUninitialize();
}

void AudioEngine::Stop() {
    m_playingTone.store(false);
    CloseStream();   // join del RenderLoop antes de resetear el ring buffer
    ClearPCM();
}

void AudioEngine::Pause() { m_paused.store(true); }
void AudioEngine::Resume() { m_paused.store(false); }
void AudioEngine::SetVolume(float v) {
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    m_volume.store(v);
}

void AudioEngine::PlayTestTone(float frequencyHz, float durationSec) {
    if (!m_running.load()) return;
    m_toneFreq.store(frequencyHz);
    m_toneEndTime.store((double)durationSec);
    m_phase = 0.0;
    m_playingTone.store(true);
}

AudioEngine::Stats AudioEngine::GetStats() const {
    Stats s;
    s.sampleRate = m_format.Format.nSamplesPerSec;
    s.bitDepth = m_format.Format.wBitsPerSample;
    s.channels = m_format.Format.nChannels;
    s.bufferFrames = m_bufferFrames;
    s.bufferMs = m_format.Format.nSamplesPerSec > 0
        ? (double)m_bufferFrames * 1000.0 / m_format.Format.nSamplesPerSec
        : 0;
    s.deviceName = m_deviceName;
    s.mode = m_modeStr;
    s.bitPerfect = m_bitPerfect;
    s.running = m_running.load();
    return s;
}

// ============================================================
// PCM desde AudioPlayer (ring buffer)
// ============================================================
void AudioEngine::PushPCM(const float* samples, int frameCount, int sourceChannels) {
    if (!samples || frameCount <= 0) return;

    const int channels = m_format.Format.nChannels > 0 ? m_format.Format.nChannels : 2;
    if (sourceChannels != channels) {
        // Nunca mezclar strides distintos: 'samples' tiene sourceChannels por frame.
        static std::atomic<bool> avisado{ false };
        if (!avisado.exchange(true)) {
            wchar_t buf[160];
            swprintf_s(buf,
                       L"[AudioEngine] PushPCM descartado: %d canales de origen vs %d del dispositivo\n",
                       sourceChannels, channels);
            OutputDebugStringW(buf);
        }
        return;
    }

    const size_t total = (size_t)frameCount * channels;

    // SPSC sin lock. Si el ring buffer está lleno, Write() devuelve menos de lo
    // pedido: se descarta el resto (nunca debería pasar en uso normal).
    size_t written = m_pcmRing.Write(samples, total);
    (void)written;
}

void AudioEngine::ClearPCM() {
    // Sin realloc y sin locks: sólo mueve el índice de lectura. Seguro desde el
    // hilo de decode (seek) y desde el hilo de control (stop).
    m_pcmRing.DropAll();
    m_playedFrames.store(0);
    m_eqResetRequested.store(true);   // limpia el estado de los filtros al cambiar de pista
}

// ============================================================
// Ecualizador de 10 bandas
// ============================================================
namespace {
    constexpr int kEqFreqs[10] = { 31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
}

void AudioEngine::SetEQ(bool enabled, const std::vector<float>& gains, float preampDB) {
    auto clampDb = [](float v) { return (std::max)(-24.0f, (std::min)(24.0f, v)); };
    {
        std::lock_guard<std::mutex> lock(m_eqMutex);
        m_eqReqEnabled = enabled;
        for (int i = 0; i < kEQ_BANDS; ++i)
            m_eqReqGains[i] = (i < (int)gains.size()) ? clampDb(gains[i]) : 0.0f;
        m_eqReqPreampLin = std::pow(10.0f, clampDb(preampDB) / 20.0f);
    }
    m_eqDirty.store(true);
}

// Solo desde el hilo de render
void AudioEngine::UpdateEqCoefficients() {
    bool  en;
    float gains[kEQ_BANDS];
    float pre;
    {
        std::lock_guard<std::mutex> lock(m_eqMutex);
        en = m_eqReqEnabled;
        std::memcpy(gains, m_eqReqGains, sizeof(gains));
        pre = m_eqReqPreampLin;
    }

    const double sr = m_format.Format.nSamplesPerSec > 0 ? (double)m_format.Format.nSamplesPerSec : 48000.0;

    if (en && !m_eqEnabled) {   // al activar: partir de estado limpio
        for (int ch = 0; ch < kEQ_MAX_CH; ++ch)
            for (int i = 0; i < kEQ_BANDS; ++i) m_eqFilters[ch][i].reset();
    }
    m_eqEnabled = en;
    m_eqPreampLin = pre;

    for (int i = 0; i < kEQ_BANDS; ++i) {
        // Banda a 0 dB (o por encima de ~Nyquist) = se salta: ahorra CPU
        const bool active = std::fabs(gains[i]) > 0.01f && kEqFreqs[i] < sr * 0.45;
        if (active && !m_eqBandActive[i]) {
            for (int ch = 0; ch < kEQ_MAX_CH; ++ch) m_eqFilters[ch][i].reset();
        }
        m_eqBandActive[i] = active;
        if (!active) continue;

        for (int ch = 0; ch < kEQ_MAX_CH; ++ch) {
            if (i == 0)                   m_eqFilters[ch][i].setLowShelf (kEqFreqs[i], gains[i], 1.0, sr);
            else if (i == kEQ_BANDS - 1)  m_eqFilters[ch][i].setHighShelf(kEqFreqs[i], gains[i], 1.0, sr);
            else                          m_eqFilters[ch][i].setPeaking  (kEqFreqs[i], gains[i], 1.0, sr);
        }
    }
}

// Solo desde el hilo de render. buf = PCM float32 interleaved.
void AudioEngine::ProcessEQ(float* buf, size_t frames, int channels) {
    if (m_eqResetRequested.exchange(false)) {
        for (int ch = 0; ch < kEQ_MAX_CH; ++ch)
            for (int i = 0; i < kEQ_BANDS; ++i) m_eqFilters[ch][i].reset();
    }
    if (m_eqDirty.exchange(false)) UpdateEqCoefficients();
    if (!m_eqEnabled || frames == 0 || channels <= 0) return;

    const int chs = (std::min)(channels, kEQ_MAX_CH);
    const bool usePre = std::fabs(m_eqPreampLin - 1.0f) > 1e-6f;

    for (int ch = 0; ch < chs; ++ch) {
        float* p = buf + ch;
        if (usePre) {
            for (size_t f = 0; f < frames; ++f) p[f * channels] *= m_eqPreampLin;
        }
        for (int b = 0; b < kEQ_BANDS; ++b) {
            if (!m_eqBandActive[b]) continue;
            Biquad& bq = m_eqFilters[ch][b];
            for (size_t f = 0; f < frames; ++f) p[f * channels] = bq.process(p[f * channels]);
        }
    }
}

int AudioEngine::QueuedFrames() {
    const int channels = m_format.Format.nChannels > 0 ? m_format.Format.nChannels : 2;
    return (int)(m_pcmRing.Count() / channels);
}

double AudioEngine::PlayedSeconds() const {
    const int sr = m_format.Format.nSamplesPerSec > 0 ? m_format.Format.nSamplesPerSec : 48000;
    return (double)m_playedFrames.load() / (double)sr;
}


// ============================================================
// Análisis de espectro (FFT radix-2 Cooley-Tukey)
// ============================================================
void AudioEngine::FFT(float* real, float* imag, int n) {
    // Bit-reversal permutation
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(real[i], real[j]); std::swap(imag[i], imag[j]); }
    }

    for (int len = 2; len <= n; len <<= 1) {
        double angle = -2.0 * 3.14159265358979323846 / len;
        float wR = (float)std::cos(angle);
        float wI = (float)std::sin(angle);
        for (int i = 0; i < n; i += len) {
            float curR = 1.0f, curI = 0.0f;
            for (int j = 0; j < len / 2; ++j) {
                float uR = real[i+j],        uI = imag[i+j];
                float vR = real[i+j+len/2] * curR - imag[i+j+len/2] * curI;
                float vI = real[i+j+len/2] * curI + imag[i+j+len/2] * curR;
                real[i+j]       = uR + vR;
                imag[i+j]       = uI + vI;
                real[i+j+len/2] = uR - vR;
                imag[i+j+len/2] = uI - vI;
                float newR = curR * wR - curI * wI;
                float newI = curR * wI + curI * wR;
                curR = newR;
                curI = newI;
            }
        }
    }
}

void AudioEngine::AnalyzeSpectrum() {
    if (!m_spectrumCallback) return;

    const int N = (int)kAnalysisSize;

    // Copiar la ventana en orden lineal + aplicar Hann
    for (int i = 0; i < N; ++i) {
        size_t src = (m_analysisWritePos + i) % kAnalysisSize;
        float hann = 0.5f * (1.0f - std::cos(2.0f * 3.14159265358979323846f * i / (N - 1)));
        m_fftReal[i] = m_analysisWindow[src] * hann;
        m_fftImag[i] = 0.0f;
    }

    FFT(m_fftReal.data(), m_fftImag.data(), N);

    const int half = N / 2;
    const int bands = 64;
    const float sampleRate = (float)(m_format.Format.nSamplesPerSec > 0 ?
                                     m_format.Format.nSamplesPerSec : 48000);
    const float fMin = 20.0f;
    const float fMax = 20000.0f;

    for (int b = 0; b < bands; ++b) {
        float f1 = fMin * std::pow(fMax / fMin, (float)b / bands);
        float f2 = fMin * std::pow(fMax / fMin, (float)(b + 1) / bands);
        int bin1 = (int)(f1 * N / sampleRate);
        int bin2 = (int)(f2 * N / sampleRate);
        if (bin2 <= bin1) bin2 = bin1 + 1;
        if (bin2 > half) bin2 = half;

        float sum = 0.0f;
        int count = 0;
        for (int k = bin1; k < bin2; ++k) {
            float mag = std::sqrt(m_fftReal[k] * m_fftReal[k] +
                                  m_fftImag[k] * m_fftImag[k]);
            sum += mag;
            count++;
        }
        float avg = count > 0 ? sum / count : 0.0f;

        // Escala dB normalizada a 0..1
        float db = 20.0f * std::log10(avg + 1e-6f);   // aprox -120..0
        float norm = (db + 80.0f) / 80.0f;            // -80..0 dB → 0..1
        if (norm < 0.0f) norm = 0.0f;
        if (norm > 1.0f) norm = 1.0f;

        // Suavizado: sube rápido, baja lento (menos parpadeo)
        const float alphaUp   = 0.70f;
        const float alphaDown = 0.25f;
        float& s = m_spectrumSmoothed[b];
        if (norm > s) s = s * (1.0f - alphaUp)   + norm * alphaUp;
        else          s = s * (1.0f - alphaDown) + norm * alphaDown;

        m_spectrumBands[b] = s;
    }

    m_spectrumCallback(m_spectrumBands);
}
