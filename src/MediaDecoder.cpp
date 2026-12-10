#include "MediaDecoder.h"

#include <windows.h>
#include <mutex>
#include <algorithm>

#pragma warning(disable: 4996)

static std::string WStringToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                                   nullptr, 0, nullptr, nullptr);
    std::string out(size, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                        out.data(), size, nullptr, nullptr);
    return out;
}

MediaDecoder::MediaDecoder() {
    m_packet = av_packet_alloc();
    m_frame  = av_frame_alloc();
}

MediaDecoder::~MediaDecoder() {
    Close();
    if (m_packet) av_packet_free(&m_packet);
    if (m_frame)  av_frame_free(&m_frame);
}

bool MediaDecoder::Open(const std::wstring& filePathUtf16, MediaInfo& outInfo) {
    Close();

    std::string path = WStringToUtf8(filePathUtf16);

    int ret = avformat_open_input(&m_fmtCtx, path.c_str(), nullptr, nullptr);
    if (ret < 0) {
        outInfo.error = "No se pudo abrir el archivo";
        return false;
    }

    ret = avformat_find_stream_info(m_fmtCtx, nullptr);
    if (ret < 0) {
        outInfo.error = "No se pudo leer info del contenedor";
        Close();
        return false;
    }

    ret = av_find_best_stream(m_fmtCtx, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (ret < 0) {
        outInfo.error = "No hay pista de audio";
        Close();
        return false;
    }
    m_audioStreamIndex = ret;

    AVStream* st = m_fmtCtx->streams[m_audioStreamIndex];

    const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) {
        outInfo.error = "Códec no soportado por FFmpeg";
        Close();
        return false;
    }

    m_codecCtx = avcodec_alloc_context3(codec);
    if (!m_codecCtx) {
        outInfo.error = "Sin memoria para el decodificador";
        Close();
        return false;
    }

    if (avcodec_parameters_to_context(m_codecCtx, st->codecpar) < 0) {
        outInfo.error = "No se pudieron copiar parámetros";
        Close();
        return false;
    }

    m_codecCtx->pkt_timebase = st->time_base;

    if (avcodec_open2(m_codecCtx, codec, nullptr) < 0) {
        outInfo.error = "No se pudo abrir el decodificador";
        Close();
        return false;
    }

    m_sampleRate   = m_codecCtx->sample_rate;
    m_outChannels  = m_codecCtx->ch_layout.nb_channels > 0 ? m_codecCtx->ch_layout.nb_channels : 2;
    m_duration     = m_fmtCtx->duration > 0 ? (double)m_fmtCtx->duration / AV_TIME_BASE : 0.0;

    if (!InitResampler()) {
        outInfo.error = "No se pudo crear el resampler";
        Close();
        return false;
    }

       outInfo.ok = true;
    outInfo.durationSec = m_duration;
    // Info del ARCHIVO (no del formato de salida del resampler)
    outInfo.sampleRate = m_codecCtx->sample_rate;
    outInfo.channels = m_codecCtx->ch_layout.nb_channels > 0 ? m_codecCtx->ch_layout.nb_channels
                                                             : m_outChannels;
    outInfo.bitrate = (int64_t)m_codecCtx->bit_rate;

    // Bit depth: probar varias fuentes
    outInfo.bitDepth = m_codecCtx->bits_per_raw_sample;
    if (outInfo.bitDepth == 0) outInfo.bitDepth = m_codecCtx->bits_per_coded_sample;
    if (outInfo.bitDepth == 0) {
        // Derivar del sample_fmt
        switch (m_codecCtx->sample_fmt) {
            case AV_SAMPLE_FMT_U8:
            case AV_SAMPLE_FMT_U8P:  outInfo.bitDepth = 8;  break;
            case AV_SAMPLE_FMT_S16:
            case AV_SAMPLE_FMT_S16P: outInfo.bitDepth = 16; break;
            case AV_SAMPLE_FMT_S32:
            case AV_SAMPLE_FMT_S32P: outInfo.bitDepth = 32; break;
            case AV_SAMPLE_FMT_FLT:
            case AV_SAMPLE_FMT_FLTP: outInfo.bitDepth = 32; break;
            case AV_SAMPLE_FMT_DBL:
            case AV_SAMPLE_FMT_DBLP: outInfo.bitDepth = 64; break;
            default: break;
        }
    }

    outInfo.codecName = codec->name ? codec->name : "?";
    outInfo.formatName = m_fmtCtx->iformat && m_fmtCtx->iformat->name ? m_fmtCtx->iformat->name : "?";

    return true;
}

bool MediaDecoder::InitResampler() {
    FreeResampler();

    // Rate de salida: el pedido por el caller (motor de audio) o el del archivo
    const int targetRate = (m_targetSampleRate > 0) ? m_targetSampleRate
                                                    : m_codecCtx->sample_rate;
    // Canales de salida: los pedidos por el caller o, si no, mono/estéreo
    const int wantCh = (m_targetChannels > 0) ? m_targetChannels
                                              : (m_outChannels == 1 ? 1 : 2);

    AVChannelLayout outLayout;
    av_channel_layout_default(&outLayout, wantCh);

    int ret = swr_alloc_set_opts2(&m_swrCtx,
        &outLayout,
        AV_SAMPLE_FMT_FLT,
        targetRate,                    // antes: m_sampleRate (no-op)
        &m_codecCtx->ch_layout,
        m_codecCtx->sample_fmt,
        m_codecCtx->sample_rate,
        0, nullptr);

    int outCh = outLayout.nb_channels;
    av_channel_layout_uninit(&outLayout);

    if (ret < 0 || !m_swrCtx) return false;
    if (swr_init(m_swrCtx) < 0) { FreeResampler(); return false; }

    m_outChannels = outCh > 0 ? outCh : 2;
    m_sampleRate  = targetRate;    // importante: el decoder ahora "es" el rate del motor
    return true;
}

void MediaDecoder::FreeResampler() {
    if (m_swrCtx) {
        swr_free(&m_swrCtx);
        m_swrCtx = nullptr;
    }
}

bool MediaDecoder::ReadNextChunk(PCMChunk& out) {
    out.samples.clear();
    out.frameCount = 0;
    out.ptsSeconds = 0;

    if (!IsOpen() || !m_swrCtx) return false;

    while (true) {
        int ret = avcodec_receive_frame(m_codecCtx, m_frame);

        if (ret == AVERROR(EAGAIN)) {
            int rd = av_read_frame(m_fmtCtx, m_packet);
            if (rd < 0) {
                avcodec_send_packet(m_codecCtx, nullptr);
                ret = avcodec_receive_frame(m_codecCtx, m_frame);
                if (ret == AVERROR_EOF || ret == AVERROR(EAGAIN)) return false;
                if (ret < 0) return false;
            } else {
                if (m_packet->stream_index != m_audioStreamIndex) {
                    av_packet_unref(m_packet);
                    continue;
                }
                int sr = avcodec_send_packet(m_codecCtx, m_packet);
                av_packet_unref(m_packet);
                if (sr < 0 && sr != AVERROR(EAGAIN)) continue;
                continue;
            }
        } else if (ret < 0) {
            return false;
        }

        int maxOutSamples = (int)av_rescale_rnd(
            swr_get_delay(m_swrCtx, m_codecCtx->sample_rate) + m_frame->nb_samples,
            m_sampleRate, m_codecCtx->sample_rate, AV_ROUND_UP);

        int outSamplesPerCh = maxOutSamples;
        int totalFloats = outSamplesPerCh * m_outChannels;

        if (totalFloats > m_outBufCapacity) {
            m_outBuf.resize(totalFloats);
            m_outBufCapacity = totalFloats;
        }

        uint8_t* outPtr = (uint8_t*)m_outBuf.data();
        int converted = swr_convert(m_swrCtx, &outPtr, outSamplesPerCh,
                                    (const uint8_t**)m_frame->extended_data,
                                    m_frame->nb_samples);

        if (converted > 0) {
            out.samples.assign(m_outBuf.begin(), m_outBuf.begin() + converted * m_outChannels);
            out.frameCount = converted;

            if (m_frame->pts != AV_NOPTS_VALUE) {
                AVRational tb = m_fmtCtx->streams[m_audioStreamIndex]->time_base;
                out.ptsSeconds = (double)m_frame->pts * av_q2d(tb);
            }

            av_frame_unref(m_frame);
            return true;
        }

        av_frame_unref(m_frame);
    }
}

void MediaDecoder::Seek(double seconds) {
    if (!IsOpen()) return;
    int64_t ts = (int64_t)(seconds * AV_TIME_BASE);
    av_seek_frame(m_fmtCtx, -1, ts, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(m_codecCtx);
    if (m_swrCtx) { swr_close(m_swrCtx); swr_init(m_swrCtx); }
}

void MediaDecoder::Close() {
    FreeResampler();
    if (m_codecCtx) avcodec_free_context(&m_codecCtx);
    if (m_fmtCtx)   avformat_close_input(&m_fmtCtx);
    m_audioStreamIndex = -1;
    m_sampleRate = 0;
    m_outChannels = 2;
    m_duration = 0;
    m_outBuf.clear();
    m_outBufCapacity = 0;
}