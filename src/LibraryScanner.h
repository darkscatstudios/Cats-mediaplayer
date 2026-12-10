#pragma once

#include <string>
#include <vector>
#include <cstdint>

struct ScannedTrack {
    std::wstring path;
    std::string  filename;
    std::string  title;
    std::string  artist;
    std::string  album;
    std::string  genre;
    std::string  year;
    std::string  codec;
    std::string  container;
    double       duration = 0;
    int64_t      filesize = 0;
    int          sampleRate = 0;
    int          channels = 0;
    int          bitDepth = 0;
    std::string  coverBase64;
    std::string  coverMime;
};

struct ScannedVideo {
    std::wstring path;
    std::string  filename;
    std::string  title;
    std::string  container;
    double       duration = 0;
    int64_t      filesize = 0;
    int          width = 0;
    int          height = 0;
    double       fps = 0.0;
    std::string  videoCodec;
    std::string  audioCodec;
    int64_t      bitrate = 0;
};

class LibraryScanner {
public:
    // Audio
    static std::vector<ScannedTrack> ScanFolder(const std::wstring& folderPath, bool recursive = true);
    static bool ScanFile(const std::wstring& filePath, ScannedTrack& out);
    static bool ScanFileSafe(const std::wstring& filePath, ScannedTrack& out);

    // Vídeo
    static std::vector<ScannedVideo> ScanFolderVideos(const std::wstring& folderPath, bool recursive = true);
    static bool ScanVideoFile(const std::wstring& filePath, ScannedVideo& out);
    static bool ScanVideoFileSafe(const std::wstring& filePath, ScannedVideo& out);

private:
    static bool IsAudioFile(const std::wstring& ext);
    static bool IsVideoFile(const std::wstring& ext);

    // Implementaciones internas (SEH-safe wrapper calls these)
    static bool ScanFileImpl(const std::wstring& filePath, ScannedTrack& out);
    static bool ScanVideoFileImpl(const std::wstring& filePath, ScannedVideo& out);

    static std::vector<ScannedTrack> ScanFolderRec(
        const std::wstring& folderPath, bool recursive, int depth);
    static std::vector<ScannedVideo> ScanFolderVideosRec(
        const std::wstring& folderPath, bool recursive, int depth);
};