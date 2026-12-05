#pragma once
#include "core/types.hpp"
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace af::media {

struct FfmpegPaths {
    bool valid = false;
    std::wstring ffmpegExe;
    std::wstring ffprobeExe;
};

FfmpegPaths findFfmpeg();
MediaInfo probeMedia(const FfmpegPaths& ff, const std::wstring& inputPath);

// Extracts one RGB24 frame of exact size (w * h * 3) at timeSec, matching fillFrame crop/pad mode.
bool extractRgbFrame(const FfmpegPaths& ff,
                     const std::wstring& inputPath,
                     double timeSec,
                     int w, int h,
                     bool fillFrame,
                     std::vector<uint8_t>& outRgb);

// Extracts up to maxFrames evenly-spaced preview frames in a SINGLE fast FFmpeg pass.
bool extractPreviewStrip(const FfmpegPaths& ff,
                         const std::wstring& inputPath,
                         double durationSec,
                         int w, int h,
                         bool fillFrame,
                         int maxFrames,
                         std::vector<std::vector<uint8_t>>& outFrames,
                         std::atomic<bool>* cancelFlag = nullptr);

// Writes a JPEG file directly from an RGB24 frame buffer (used for Wallpaper Engine preview.jpg).
bool saveRgbAsJpeg(const FfmpegPaths& ff,
                   const uint8_t* rgb,
                   int w, int h,
                   const std::wstring& outJpgPath);

class DecodeStream {
public:
    ~DecodeStream();
    bool open(const FfmpegPaths& ff,
              const std::wstring& inputPath,
              int cols, int rows,
              double outFps,
              bool fillFrame);
    bool readFrame(std::vector<uint8_t>& rgbFrame);
    void close();

private:
    HANDLE hProc_ = nullptr;
    HANDLE hPipeRead_ = nullptr;
    size_t frameBytes_ = 0;
};

class EncodeStream {
public:
    ~EncodeStream();
    bool open(const FfmpegPaths& ff,
              const std::wstring& outMp4Path,
              const std::wstring& audioSourcePath,
              bool keepAudio,
              int width, int height,
              double fps,
              int crf);
    bool writeFrame(const uint8_t* rgb, size_t bytes);
    bool finish(std::string* outError = nullptr);
    void abort();

private:
    void stopErrThread();
    HANDLE hProc_ = nullptr;
    HANDLE hPipeWrite_ = nullptr;
    HANDLE hErrRead_ = nullptr;
    std::thread errThread_;
    std::mutex errMu_;
    std::string errLog_;
};

} // namespace af::media
