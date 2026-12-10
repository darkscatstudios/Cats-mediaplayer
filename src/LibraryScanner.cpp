#include "LibraryScanner.h"

#include <windows.h>
#include <shlwapi.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <functional>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavcodec/codec_desc.h>
#include <libavutil/avutil.h>
#include <libavutil/dict.h>
#include <libavutil/channel_layout.h>
}

#pragma comment(lib, "shlwapi.lib")
#pragma warning(disable: 4996)

// ============================================================
// Límites
// ============================================================
static constexpr int kMaxScanDepth = 8;

// ============================================================
// UTF-16 → UTF-8
// ============================================================
static std::string W2U8(const std::wstring& w) {
    if (w.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                                   nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                        out.data(), size, nullptr, nullptr);
    return out;
}

// ============================================================
// Tag de AVDictionary
// ============================================================
static std::string GetTag(AVDictionary* dict, const char* key) {
    if (!dict) return {};
    AVDictionaryEntry* e = av_dict_get(dict, key, nullptr, AV_DICT_IGNORE_SUFFIX);
    if (!e || !e->value) return {};
    return std::string(e->value);
}

// ============================================================
// Base64
// ============================================================
static std::string EncodeCoverBase64(const uint8_t* data, size_t size) {
    if (!data || size == 0) return {};
    if (size > 200 * 1024) return {};

    static const char* alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    std::string out;
    out.reserve(((size + 2) / 3) * 4);

    size_t i = 0;
    while (i + 3 <= size) {
        uint32_t n = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
        out += alphabet[(n >> 18) & 0x3F];
        out += alphabet[(n >> 12) & 0x3F];
        out += alphabet[(n >> 6)  & 0x3F];
        out += alphabet[n         & 0x3F];
        i += 3;
    }
    if (i + 1 == size) {
        uint32_t n = (data[i] << 16);
        out += alphabet[(n >> 18) & 0x3F];
        out += alphabet[(n >> 12) & 0x3F];
        out += "==";
    } else if (i + 2 == size) {
        uint32_t n = (data[i] << 16) | (data[i + 1] << 8);
        out += alphabet[(n >> 18) & 0x3F];
        out += alphabet[(n >> 12) & 0x3F];
        out += alphabet[(n >> 6)  & 0x3F];
        out += "=";
    }
    return out;
}

// ============================================================
// Extensiones
// ============================================================
bool LibraryScanner::IsAudioFile(const std::wstring& ext) {
    static const wchar_t* exts[] = {
        L"mp3", L"flac", L"wav", L"ogg", L"opus", L"m4a", L"aac", L"wma",
        L"aiff", L"aif", L"alac", L"ape", L"wv", L"dsf", L"dff", L"ac3", L"dts",
        L"mp4", L"m4v", L"webm", L"mov", L"mkv",
        nullptr
    };
    for (int i = 0; exts[i] != nullptr; ++i) {
        if (ext == exts[i]) return true;
    }
    return false;
}

bool LibraryScanner::IsVideoFile(const std::wstring& ext) {
    static const wchar_t* exts[] = {
        L"mp4", L"mkv", L"avi", L"mov", L"webm", L"m4v", L"flv", L"wmv",
        L"mpg", L"mpeg", L"ts", L"m2ts", L"ogv", L"3gp", L"vob", L"divx",
        nullptr
    };
    for (int i = 0; exts[i] != nullptr; ++i) {
        if (ext == exts[i]) return true;
    }
    return false;
}

// ============================================================
// AUDIO: implementación
// ============================================================
bool LibraryScanner::ScanFileImpl(const std::wstring& filePath, ScannedTrack& out) {
    std::string utf8path = W2U8(filePath);
    if (utf8path.empty()) return false;

    AVFormatContext* fmt = nullptr;
    int ret = avformat_open_input(&fmt, utf8path.c_str(), nullptr, nullptr);
    if (ret < 0) return false;

    ret = avformat_find_stream_info(fmt, nullptr);
    if (ret < 0) { avformat_close_input(&fmt); return false; }

    int audioIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (audioIdx < 0) { avformat_close_input(&fmt); return false; }

    AVStream* st = fmt->streams[audioIdx];
    AVCodecParameters* par = st->codecpar;

    out.path = filePath;

    {
        std::wstring fn = filePath;
        size_t pos = fn.find_last_of(L"\\/");
        if (pos != std::wstring::npos) fn = fn.substr(pos + 1);
        size_t dot = fn.find_last_of(L'.');
        if (dot != std::wstring::npos) fn = fn.substr(0, dot);
        out.filename = W2U8(fn);
    }

    AVDictionary* meta = fmt->metadata;
    out.title  = GetTag(meta, "title");
    out.artist = GetTag(meta, "artist");
    if (out.artist.empty()) out.artist = GetTag(meta, "album_artist");
    out.album  = GetTag(meta, "album");
    out.genre  = GetTag(meta, "genre");
    out.year   = GetTag(meta, "date");
    if (out.year.empty()) out.year = GetTag(meta, "year");

    if (out.title.empty())  out.title  = out.filename;
    if (out.artist.empty()) out.artist = "Artista desconocido";
    if (out.album.empty())  out.album  = "Álbum desconocido";
    if (out.genre.empty())  out.genre  = "Sin género";

    const AVCodecDescriptor* desc = avcodec_descriptor_get(par->codec_id);
    if (desc && desc->name) out.codec = desc->name;
    if (fmt->iformat && fmt->iformat->name) out.container = fmt->iformat->name;

    out.duration = fmt->duration > 0 ? (double)fmt->duration / AV_TIME_BASE : 0;
    if (out.duration == 0 && st->duration > 0) {
        out.duration = (double)st->duration * av_q2d(st->time_base);
    }

    out.sampleRate = par->sample_rate;
    out.channels = par->ch_layout.nb_channels;
    if (out.channels == 0) out.channels = 2;

    out.bitDepth = par->bits_per_raw_sample;
    if (out.bitDepth == 0) out.bitDepth = par->bits_per_coded_sample;
    if (out.bitDepth == 0) {
        // Derivar del sample format cuando el contenedor no lo indica
        // (típico en MP3, OGG, Opus...)
        switch (par->format) {
            case AV_SAMPLE_FMT_U8:
            case AV_SAMPLE_FMT_U8P:  out.bitDepth = 8;  break;
            case AV_SAMPLE_FMT_S16:
            case AV_SAMPLE_FMT_S16P: out.bitDepth = 16; break;
            case AV_SAMPLE_FMT_S32:
            case AV_SAMPLE_FMT_S32P: out.bitDepth = 32; break;
            case AV_SAMPLE_FMT_FLT:
            case AV_SAMPLE_FMT_FLTP: out.bitDepth = 24; break;  // float suele venir de 24-bit fuente
            case AV_SAMPLE_FMT_DBL:
            case AV_SAMPLE_FMT_DBLP: out.bitDepth = 32; break;
            default:                 out.bitDepth = 16; break;
        }
    }

    // Carátula
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        AVStream* s = fmt->streams[i];
        if (s->disposition & AV_DISPOSITION_ATTACHED_PIC) {
            AVPacket& pkt = s->attached_pic;
            if (pkt.data && pkt.size > 0) {
                std::string b64 = EncodeCoverBase64(pkt.data, pkt.size);
                if (!b64.empty()) {
                    out.coverBase64 = b64;
                    const uint8_t* d = pkt.data;
                    if (pkt.size >= 3 && d[0] == 0xFF && d[1] == 0xD8) {
                        out.coverMime = "image/jpeg";
                    } else if (pkt.size >= 8 && d[0] == 0x89 && d[1] == 'P' &&
                               d[2] == 'N' && d[3] == 'G') {
                        out.coverMime = "image/png";
                    } else {
                        out.coverMime = "image/jpeg";
                    }
                    break;
                }
            }
        }
    }

    // Tamaño
    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    if (GetFileAttributesExW(filePath.c_str(), GetFileExInfoStandard, &fad)) {
        LARGE_INTEGER sz;
        sz.HighPart = fad.nFileSizeHigh;
        sz.LowPart  = fad.nFileSizeLow;
        out.filesize = sz.QuadPart;
    }

    avformat_close_input(&fmt);
    return true;
}

// ============================================================
// SEH: función mínima, SIN objetos con destructor (C2712)
// Solo contiene el __try/__except; el logging va fuera.
// ============================================================
template <typename T>
static bool SehInvoke(bool (*fn)(const std::wstring&, T&),
                      const std::wstring& path, T& out, bool& crashed) {
    bool result = false;
    crashed = false;
    __try {
        result = fn(path, out);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        crashed = true;
        result = false;
    }
    return result;
}

// ============================================================
// AUDIO: SEH wrapper (sin objetos locales dentro de __try)
// ============================================================
bool LibraryScanner::ScanFileSafe(const std::wstring& filePath, ScannedTrack& out) {
    bool crashed = false;
    bool result = SehInvoke<ScannedTrack>(&LibraryScanner::ScanFileImpl, filePath, out, crashed);
    if (!result) {
        std::wstring msg = crashed ? L"[Scanner] EXCEPCION audio: " : L"[Scanner] FALLO audio: ";
        msg += filePath;
        msg += L"\n";
        OutputDebugStringW(msg.c_str());
    }
    return result;
}

bool LibraryScanner::ScanFile(const std::wstring& filePath, ScannedTrack& out) {
    return ScanFileSafe(filePath, out);
}

// ============================================================
// Escaneo en paralelo (helpers)
// ============================================================
namespace {

// Listado recursivo. Rápido: solo FindFirstFile, sin abrir archivos.
template <typename Filtro>
void RecolectarArchivos(const std::wstring& folderPath, bool recursive, int depth,
                        Filtro&& filtro, std::vector<std::wstring>& out) {
    if (depth > kMaxScanDepth) return;
    if (folderPath.length() >= MAX_PATH - 8) return;

    std::wstring pattern = folderPath + L"\\*";
    WIN32_FIND_DATAW fd = {};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;

        std::wstring fullPath = folderPath + L"\\" + name;
        if (fullPath.length() >= MAX_PATH - 8) continue;

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (recursive) {
                if (name == L"$RECYCLE.BIN" ||
                    name == L"System Volume Information" ||
                    name == L"__MACOSX" ||
                    (!name.empty() && name[0] == L'.')) continue;
                RecolectarArchivos(fullPath, true, depth + 1, filtro, out);
            }
        } else {
            size_t dot = name.find_last_of(L'.');
            if (dot == std::wstring::npos) continue;
            std::wstring ext = name.substr(dot + 1);
            std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
            if (filtro(ext)) out.push_back(fullPath);
        }
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
}

// Procesa N rutas en paralelo con un pool de threads.
// scanSafe debe ser thread-safe (FFmpeg lo es para abrir/leer archivos independientes).
template <typename T>
std::vector<T> ProcesarEnParalelo(const std::vector<std::wstring>& rutas,
                                   bool (*scanSafe)(const std::wstring&, T&)) {
    std::vector<T> result;
    if (rutas.empty()) return result;

    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 4;
    // 4 threads es el punto dulce: más allá no acelera (I/O bound) y satura
    size_t numThreads = (std::min)({ static_cast<size_t>(hw), size_t{4}, rutas.size() });
    if (numThreads == 0) numThreads = 1;

    std::atomic<size_t> nextIdx{0};
    std::mutex resultMutex;

    auto worker = [&]() {
        while (true) {
            size_t idx = nextIdx.fetch_add(1, std::memory_order_relaxed);
            if (idx >= rutas.size()) break;

            T item;
            if (scanSafe(rutas[idx], item)) {
                std::lock_guard<std::mutex> lock(resultMutex);
                result.push_back(std::move(item));
            }
        }
    };

    std::vector<std::thread> threads;
    threads.reserve(numThreads);
    for (size_t i = 0; i < numThreads; ++i) threads.emplace_back(worker);
    for (auto& t : threads) t.join();

    return result;
}

}  // namespace

std::vector<ScannedTrack> LibraryScanner::ScanFolderRec(
        const std::wstring& folderPath, bool recursive, int depth) {
    if (depth > kMaxScanDepth) return {};

    // Fase 1: listar (rápido, secuencial)
    std::vector<std::wstring> rutas;
    RecolectarArchivos(folderPath, recursive, depth,
        [](const std::wstring& ext) { return IsAudioFile(ext); },
        rutas);

    // Fase 2: procesar (lento, en paralelo)
    return ProcesarEnParalelo<ScannedTrack>(rutas, &LibraryScanner::ScanFileSafe);
}

std::vector<ScannedTrack> LibraryScanner::ScanFolder(const std::wstring& folderPath, bool recursive) {
    return ScanFolderRec(folderPath, recursive, 0);
}

// ============================================================
// VÍDEO: implementación
// ============================================================
bool LibraryScanner::ScanVideoFileImpl(const std::wstring& filePath, ScannedVideo& out) {
    std::string utf8path = W2U8(filePath);
    if (utf8path.empty()) return false;

    AVFormatContext* fmt = nullptr;
    int ret = avformat_open_input(&fmt, utf8path.c_str(), nullptr, nullptr);
    if (ret < 0) return false;

    ret = avformat_find_stream_info(fmt, nullptr);
    if (ret < 0) { avformat_close_input(&fmt); return false; }

    out.path = filePath;

    {
        std::wstring fn = filePath;
        size_t pos = fn.find_last_of(L"\\/");
        if (pos != std::wstring::npos) fn = fn.substr(pos + 1);
        size_t dot = fn.find_last_of(L'.');
        if (dot != std::wstring::npos) fn = fn.substr(0, dot);
        out.filename = W2U8(fn);
        out.title = out.filename;
    }

    if (fmt->iformat && fmt->iformat->name) {
        std::string name = fmt->iformat->name;
        size_t comma = name.find(',');
        if (comma != std::string::npos) name = name.substr(0, comma);
        out.container = name;
    }

    out.duration = fmt->duration > 0 ? (double)fmt->duration / AV_TIME_BASE : 0.0;
    out.bitrate = fmt->bit_rate;

    int videoIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (videoIdx >= 0) {
        AVStream* st = fmt->streams[videoIdx];
        AVCodecParameters* par = st->codecpar;
        out.width  = par->width;
        out.height = par->height;
        if (st->avg_frame_rate.den > 0) {
            out.fps = (double)st->avg_frame_rate.num / (double)st->avg_frame_rate.den;
        }
        const AVCodecDescriptor* desc = avcodec_descriptor_get(par->codec_id);
        if (desc && desc->name) out.videoCodec = desc->name;
    }

    int audioIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (audioIdx >= 0) {
        AVStream* st = fmt->streams[audioIdx];
        const AVCodecDescriptor* desc = avcodec_descriptor_get(st->codecpar->codec_id);
        if (desc && desc->name) out.audioCodec = desc->name;
    }

    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    if (GetFileAttributesExW(filePath.c_str(), GetFileExInfoStandard, &fad)) {
        LARGE_INTEGER sz;
        sz.HighPart = fad.nFileSizeHigh;
        sz.LowPart  = fad.nFileSizeLow;
        out.filesize = sz.QuadPart;
    }

    avformat_close_input(&fmt);
    return true;
}

// ============================================================
// VÍDEO: SEH wrapper (sin objetos locales dentro de __try)
// ============================================================
bool LibraryScanner::ScanVideoFileSafe(const std::wstring& filePath, ScannedVideo& out) {
    bool crashed = false;
    bool result = SehInvoke<ScannedVideo>(&LibraryScanner::ScanVideoFileImpl, filePath, out, crashed);
    if (!result) {
        std::wstring msg = crashed ? L"[Scanner] EXCEPCION video: " : L"[Scanner] FALLO video: ";
        msg += filePath;
        msg += L"\n";
        OutputDebugStringW(msg.c_str());
    }
    return result;
}

bool LibraryScanner::ScanVideoFile(const std::wstring& filePath, ScannedVideo& out) {
    return ScanVideoFileSafe(filePath, out);
}

std::vector<ScannedVideo> LibraryScanner::ScanFolderVideosRec(
        const std::wstring& folderPath, bool recursive, int depth) {
    if (depth > kMaxScanDepth) return {};

    std::vector<std::wstring> rutas;
    RecolectarArchivos(folderPath, recursive, depth,
        [](const std::wstring& ext) { return IsVideoFile(ext); },
        rutas);

    return ProcesarEnParalelo<ScannedVideo>(rutas, &LibraryScanner::ScanVideoFileSafe);
}

std::vector<ScannedVideo> LibraryScanner::ScanFolderVideos(const std::wstring& folderPath, bool recursive) {
    return ScanFolderVideosRec(folderPath, recursive, 0);
}