#pragma once

#include <string>
#include <vector>
#include <atomic>
#include <cstdint>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}

struct MediaInfo {
    bool ok = false;
    std::string error;

    double durationSec = 0;
    int sampleRate = 0;
    int channels = 0;
    int bitDepth = 0;              // NUEVO
    int64_t bitrate = 0;
    std::string codecName;
    std::string formatName;
};

struct PCMChunk {
    std::vector<float> samples;
    int frameCount = 0;
    double ptsSeconds = 0;
};

class MediaDecoder {
public:
    MediaDecoder();
    ~MediaDecoder();

    bool Open(const std::wstring& filePathUtf16, MediaInfo& outInfo);
    bool ReadNextChunk(PCMChunk& out);
    void Seek(double seconds);
    void Close();

    bool IsOpen() const { return m_fmtCtx != nullptr; }
    int SampleRate() const { return m_sampleRate; }
    int Channels() const { return m_outChannels; }
    double Duration() const { return m_duration; }

    // Formato de salida deseado (el del motor de audio). 0 = el del archivo / estéreo.
    void SetTargetSampleRate(int r) { m_targetSampleRate = r > 0 ? r : 0; }
    void SetTargetChannels(int c)   { m_targetChannels   = c > 0 ? c : 0; }
    bool ReinitResampler()          { return m_codecCtx && InitResampler(); }

private:
    bool InitResampler();
    void FreeResampler();

    AVFormatContext* m_fmtCtx = nullptr;
    AVCodecContext*  m_codecCtx = nullptr;
    SwrContext*      m_swrCtx = nullptr;
    AVPacket*        m_packet = nullptr;
    AVFrame*         m_frame = nullptr;

    int m_audioStreamIndex = -1;

    int      m_outChannels = 2;
    int      m_sampleRate = 48000;
    double   m_duration = 0.0;

    int      m_targetSampleRate = 0;   // 0 = usar el del archivo
    int      m_targetChannels   = 0;   // 0 = 1 o 2 según el archivo

    std::vector<float> m_outBuf;
    int m_outBufCapacity = 0;
};