#pragma once
#include "core/types.hpp"
#include "core/ffmpeg_pipe.hpp"
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace af::render {

struct GlyphAtlas {
    int cellW = 8;
    int cellH = 16;
    std::wstring fontName;
    std::wstring charset;
    std::vector<uint8_t> alphas; // glyphCount * cellW * cellH (0..255)
    int glyphCount = 0;

    const uint8_t* glyph(int idx) const {
        return alphas.data() + static_cast<size_t>(idx) * static_cast<size_t>(cellW) * static_cast<size_t>(cellH);
    }
};

// Computes grid columns/rows cleanly fitted inside (outW x outH).
void computeGridDims(const AsciiConfig& cfg, int outW, int outH, int& outCols, int& outRows, int& outCellW, int& outCellH);

// Builds grayscale anti-aliased glyph bitmap atlas using GDI+ (thread-safe per call after GdiplusStartup).
GlyphAtlas buildGlyphAtlas(const AsciiConfig& cfg);

// Renders a single downscaled (cols x rows) RGB24 frame into an (outW x outH) RGB24 canvas.
void renderAsciiFrameRgb24(const GlyphAtlas& atlas,
                           const AsciiConfig& cfg,
                           const uint8_t* srcCellsRgb, int cols, int rows,
                           uint8_t* dstRgb24, int outW, int outH);

// Renders RGB24 -> BGRA32 buffer (for GDI+ / Win32 live UI preview without extra copies).
void rgb24ToBgra32(const uint8_t* srcRgb, uint8_t* dstBgra, int w, int h);

// End-to-end streaming render of inputPath -> outMp4Path (+ optional previewJpgPath).
bool renderVideoToMp4(const af::media::FfmpegPaths& ff,
                      const std::wstring& inputPath,
                      const MediaInfo& mediaInfo,
                      const AsciiConfig& cfg,
                      const std::wstring& outMp4Path,
                      const std::wstring& previewJpgPath,
                      std::atomic<bool>& cancelFlag,
                      const std::function<void(const RenderProgress&)>& onProgress,
                      std::string* outError = nullptr);

} // namespace af::render
