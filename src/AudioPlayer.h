#pragma once

#include "MediaDecoder.h"
#include "AudioEngine.h"
#include <string>
#include <thread>
#include <atomic>
#include <mutex>
#include <functional>

using PositionCallback = std::function<void(double posSeconds, double durationSeconds, const std::string& state)>;

class AudioPlayer {
public:
    AudioPlayer(AudioEngine* engine);
    ~AudioPlayer();

    bool PlayFile(const std::wstring& filePathUtf16, std::string& outError);

    void Pause();
    void Resume();
    void Stop();
    void Seek(double seconds);

    bool IsPlaying() const { return m_running.load(); }
    double Position() const;
    double Duration() const { return m_duration; }

    void SetPositionCallback(PositionCallback cb) { m_posCb = std::move(cb); }
    MediaInfo LastInfo() const { return m_lastInfo; }

private:
    void DecodeLoop();

    AudioEngine* m_engine = nullptr;
    MediaDecoder m_decoder;

    std::thread m_decodeThread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_shouldStop{false};

    std::atomic<double> m_seekRequest{-1.0};
    std::atomic<double> m_posOffset{0.0};   // posición absoluta del último seek (el motor cuenta desde 0 tras ClearPCM)

    MediaInfo m_lastInfo;
    double m_duration = 0.0;
    std::mutex m_mutex;

    PositionCallback m_posCb;
};