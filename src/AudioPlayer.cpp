#include "AudioPlayer.h"

#include <chrono>
#include <string>
#include <thread>
#include <windows.h>   // OutputDebugStringW

AudioPlayer::AudioPlayer(AudioEngine* engine) : m_engine(engine) {}

AudioPlayer::~AudioPlayer() {
    Stop();
}

bool AudioPlayer::PlayFile(const std::wstring& filePathUtf16, std::string& outError) {
    Stop();

    MediaInfo info;
    if (!m_decoder.Open(filePathUtf16, info)) {
        outError = info.error.empty() ? "Error desconocido" : info.error;
        return false;
    }

    m_lastInfo = info;
    m_duration = info.durationSec;

    OutputDebugStringW((L"[Player] Decoder OK: dur=" +
                        std::to_wstring(info.durationSec) +
                        L"s SR=" + std::to_wstring(info.sampleRate) +
                        L" ch=" + std::to_wstring(info.channels) +
                        L" codec=" + std::wstring(info.codecName.begin(), info.codecName.end()) +
                        L"\n").c_str());

    // ─── FIX: el motor NO se cierra entre canciones ───
    // Antes hacíamos m_engine->Stop() siempre, pero eso cierra el stream de WASAPI
    // sin reabrirlo: la siguiente canción no suena hasta pulsar "Restaurar audio".
    // Ahora el motor se abre UNA vez y se mantiene vivo; solo limpiamos la cola.
    if (m_engine && !m_engine->IsRunning()) {
        OutputDebugStringW(L"[Player] Motor inactivo → abriendo WASAPI\n");
        AudioConfig cfg;
        cfg.mode         = OutputMode::WasapiShared;
        cfg.deviceId     = L"";
        cfg.sampleRate   = 48000;
        cfg.bitDepth     = 24;
        cfg.bufferPreset = 2;
        cfg.bitPerfect   = false;
        cfg.exclusive    = false;
        AudioConfigResult r = m_engine->ApplyConfig(cfg);
        if (!r.ok) {
            outError = "No se pudo abrir el stream de audio";
            return false;
        }
        OutputDebugStringW((L"[Player] Motor abierto a " +
                            std::to_wstring(r.sampleRate) + L" Hz\n").c_str());
    } else if (m_engine) {
        OutputDebugStringW(L"[Player] Motor ya activo, reutilizando\n");
        m_engine->ClearPCM();
    }

    // ─── FIX chipmunk: resamplear al rate REAL del motor ───
    // El motor WASAPI va a un rate fijo (mix format, típicamente 48000).
    // Si el archivo es 44100, hay que resamplear o suena 1.088× más rápido.
    if (m_engine) {
        const AudioEngine::Stats engineStats = m_engine->GetStats();
        const int engineRate = engineStats.sampleRate;
        // El decoder DEBE emitir el mismo número de canales que el dispositivo.
        // Si no, PushPCM usa el stride del dispositivo sobre un buffer con menos
        // canales (mono): lee fuera de rango y suena al doble de velocidad.
        const int engineChannels = engineStats.channels > 0 ? engineStats.channels : 2;
        m_decoder.SetTargetChannels(engineChannels);
        m_lastInfo.channels = engineChannels;
        if (engineRate > 0 && engineRate != info.sampleRate) {
            OutputDebugStringW((L"[Player] Resample: " +
                                std::to_wstring(info.sampleRate) + L" Hz → " +
                                std::to_wstring(engineRate) + L" Hz\n").c_str());
            m_decoder.SetTargetSampleRate(engineRate);
            if (!m_decoder.ReinitResampler()) {
                outError = "No se pudo rearmar el resampler";
                return false;
            }
            m_lastInfo.sampleRate = engineRate;
        } else {
            // Mismo rate: rearmar el resampler por defecto (no-op)
            m_decoder.SetTargetSampleRate(engineRate > 0 ? engineRate : info.sampleRate);
            if (!m_decoder.ReinitResampler()) {
                outError = "No se pudo rearmar el resampler";
                return false;
            }
        }
    }

    m_running = true;
    m_paused = false;
    m_shouldStop = false;
    m_seekRequest = -1.0;
    m_posOffset = 0.0;
    m_engine->ClearPCM();
    m_engine->Resume();
    OutputDebugStringW(L"[Player] Motor.Resume OK\n");

    m_decodeThread = std::thread(&AudioPlayer::DecodeLoop, this);
    OutputDebugStringW(L"[Player] DecodeThread lanzado\n");
    return true;
}

void AudioPlayer::DecodeLoop() {
    OutputDebugStringW(L"[Player] DecodeLoop START\n");

    const int sampleRate = m_decoder.SampleRate() > 0 ? m_decoder.SampleRate() : 48000;
    const int targetQueueFrames = sampleRate / 2;
    OutputDebugStringW((L"[Player] targetQueueFrames=" + std::to_wstring(targetQueueFrames) + L"\n").c_str());

    auto lastPosReport = std::chrono::steady_clock::now();
    int chunksLeidos = 0;
    int iteracionesAtascado = 0;

    while (m_running.load() && !m_shouldStop.load()) {
        double seek = m_seekRequest.exchange(-1.0);
        if (seek >= 0) {
            m_engine->ClearPCM();
            m_decoder.Seek(seek);
            m_posOffset = seek;
            continue;
        }

        if (m_paused.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }

        if (m_engine->QueuedFrames() > targetQueueFrames) {
            iteracionesAtascado++;
            if (iteracionesAtascado == 100) {
                OutputDebugStringW((L"[Player] ATASCADO: cola=" +
                                    std::to_wstring(m_engine->QueuedFrames()) +
                                    L" frames, chunks leidos=" +
                                    std::to_wstring(chunksLeidos) + L"\n").c_str());
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            continue;
        }
        iteracionesAtascado = 0;

        PCMChunk chunk;
        if (!m_decoder.ReadNextChunk(chunk)) {
            OutputDebugStringW((L"[Player] Fin de archivo. Chunks leidos=" +
                                std::to_wstring(chunksLeidos) + L"\n").c_str());
            // Fin de archivo: queda hasta ~0.5 s de audio en el buffer. Se espera a que
            // suene antes de avisar 'stopped' (si no, se corta la cola / se adelanta la siguiente pista).
            for (int i = 0; i < 300 && !m_shouldStop.load() && m_engine->QueuedFrames() > 0; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            break;
        }

        chunksLeidos++;
        if (chunksLeidos == 1) {
            OutputDebugStringW((L"[Player] Primer chunk: " +
                                std::to_wstring(chunk.frameCount) + L" frames\n").c_str());
        }

        m_engine->PushPCM(chunk.samples.data(), chunk.frameCount, m_decoder.Channels());

        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPosReport).count() > 200) {
            if (m_posCb) {
                double pos = m_posOffset.load() + m_engine->PlayedSeconds();
                std::string st = m_paused.load() ? "paused" : "playing";
                m_posCb(pos, m_duration, st);
                OutputDebugStringW((L"[Player] pos=" + std::to_wstring(pos) + L"\n").c_str());
            }
            lastPosReport = now;
        }
    }

    OutputDebugStringW(L"[Player] DecodeLoop EXIT\n");

    if (m_posCb) {
        m_posCb(m_posOffset.load() + m_engine->PlayedSeconds(), m_duration, "stopped");
    }

    m_running = false;
}

void AudioPlayer::Pause() {
    m_paused = true;
    m_engine->Pause();
}
void AudioPlayer::Resume() {
    m_paused = false;
    m_engine->Resume();
}
void AudioPlayer::Stop() {
    m_shouldStop = true;
    m_running = false;
    if (m_decodeThread.joinable()) m_decodeThread.join();

    m_engine->ClearPCM();
    m_decoder.Close();
    m_duration = 0;
}

void AudioPlayer::Seek(double seconds) {
    m_seekRequest = seconds;
}

double AudioPlayer::Position() const {
    return m_engine ? m_posOffset.load() + m_engine->PlayedSeconds() : 0.0;
}
