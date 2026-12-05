#include "core/ascii_renderer.hpp"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace af::render {

namespace {

static inline uint8_t clampByte(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static inline float clamp01(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

} // namespace

void computeGridDims(const AsciiConfig& cfg, int outW, int outH, int& outCols, int& outRows, int& outCellW, int& outCellH) {
    outCellH = std::clamp(cfg.cellHeight, 8, 36);
    outCellW = std::max(4, static_cast<int>(std::round(outCellH * 0.50f)));
    outCols = std::max(16, outW / outCellW);
    outRows = std::max(12, outH / outCellH);
}

GlyphAtlas buildGlyphAtlas(const AsciiConfig& cfg) {
    GlyphAtlas atlas;
    atlas.cellH = std::clamp(cfg.cellHeight, 8, 36);
    atlas.fontName = cfg.fontName.empty() ? L"Consolas" : cfg.fontName;
    atlas.cellW = std::max(4, static_cast<int>(std::round(atlas.cellH * 0.50f)));
    atlas.charset = resolveCharset(cfg);
    if (atlas.charset.empty()) atlas.charset = L" .:-=+*#%@";
    atlas.glyphCount = static_cast<int>(atlas.charset.size());
    atlas.alphas.assign(static_cast<size_t>(atlas.glyphCount) * atlas.cellW * atlas.cellH, 0);

    Gdiplus::Bitmap bmp(atlas.cellW, atlas.cellH, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);

    Gdiplus::FontFamily fam(atlas.fontName.c_str());
    Gdiplus::FontFamily fallbackFam(L"Consolas");
    const Gdiplus::FontFamily* useFam = fam.IsAvailable() ? &fam : (fallbackFam.IsAvailable() ? &fallbackFam : Gdiplus::FontFamily::GenericMonospace());

    float emSize = static_cast<float>(atlas.cellH) * 0.84f;
    Gdiplus::Font font(useFam, emSize, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush whiteBr(Gdiplus::Color(255, 255, 255, 255));
    Gdiplus::StringFormat sf(Gdiplus::StringFormat::GenericTypographic());
    sf.SetAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsNoClip);

    Gdiplus::RectF dstRect(0.0f, 0.0f, static_cast<float>(atlas.cellW), static_cast<float>(atlas.cellH));

    // Precompute mild coverage curve so thin glyphs pop cleanly at 1080p (matches wallpaper.mp4 sharpness)
    uint8_t covLut[256];
    for (int i = 0; i < 256; ++i) {
        float a = static_cast<float>(i) / 255.0f;
        float boosted = std::pow(a, 0.78f);
        covLut[i] = clampByte(static_cast<int>(std::round(boosted * 255.0f)));
    }

    for (int gi = 0; gi < atlas.glyphCount; ++gi) {
        wchar_t ch = atlas.charset[gi];
        if (ch == L' ') continue;

        g.Clear(Gdiplus::Color(255, 0, 0, 0));
        g.DrawString(&ch, 1, &font, dstRect, &sf, &whiteBr);

        Gdiplus::BitmapData bd{};
        Gdiplus::Rect lockR(0, 0, atlas.cellW, atlas.cellH);
        if (bmp.LockBits(&lockR, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
            uint8_t* dst = atlas.alphas.data() + static_cast<size_t>(gi) * atlas.cellW * atlas.cellH;
            const uint8_t* base = static_cast<const uint8_t*>(bd.Scan0);
            for (int y = 0; y < atlas.cellH; ++y) {
                const uint8_t* row = base + y * bd.Stride;
                for (int x = 0; x < atlas.cellW; ++x) {
                    // Use max of R/G/B as grayscale coverage
                    uint8_t b = row[x * 4 + 0];
                    uint8_t gr = row[x * 4 + 1];
                    uint8_t r = row[x * 4 + 2];
                    uint8_t mx = std::max({r, gr, b});
                    dst[y * atlas.cellW + x] = covLut[mx];
                }
            }
            bmp.UnlockBits(&bd);
        }
    }

    return atlas;
}

void renderAsciiFrameRgb24(const GlyphAtlas& atlas,
                           const AsciiConfig& cfg,
                           const uint8_t* srcCellsRgb, int cols, int rows,
                           uint8_t* dstRgb24, int outW, int outH) {
    if (!srcCellsRgb || !dstRgb24 || cols <= 0 || rows <= 0 || outW <= 0 || outH <= 0 || atlas.glyphCount <= 0) return;

    const uint8_t bgR = static_cast<uint8_t>((cfg.bgRgb >> 16) & 0xFF);
    const uint8_t bgG = static_cast<uint8_t>((cfg.bgRgb >> 8) & 0xFF);
    const uint8_t bgB = static_cast<uint8_t>(cfg.bgRgb & 0xFF);

    const uint8_t fgR = static_cast<uint8_t>((cfg.fgRgb >> 16) & 0xFF);
    const uint8_t fgG = static_cast<uint8_t>((cfg.fgRgb >> 8) & 0xFF);
    const uint8_t fgB = static_cast<uint8_t>(cfg.fgRgb & 0xFF);

    const uint8_t fg2R = static_cast<uint8_t>((cfg.fg2Rgb >> 16) & 0xFF);
    const uint8_t fg2G = static_cast<uint8_t>((cfg.fg2Rgb >> 8) & 0xFF);
    const uint8_t fg2B = static_cast<uint8_t>(cfg.fg2Rgb & 0xFF);

    // Fill entire canvas row 0 with BG color, then memcpy across rows (super fast)
    for (int x = 0; x < outW; ++x) {
        dstRgb24[x * 3 + 0] = bgR;
        dstRgb24[x * 3 + 1] = bgG;
        dstRgb24[x * 3 + 2] = bgB;
    }
    const size_t stride = static_cast<size_t>(outW) * 3;
    for (int y = 1; y < outH; ++y) {
        std::memcpy(dstRgb24 + static_cast<size_t>(y) * stride, dstRgb24, stride);
    }

    // Center ASCII grid neatly inside output frame
    const int gridW = cols * atlas.cellW;
    const int gridH = rows * atlas.cellH;
    const int offX = std::max(0, (outW - gridW) / 2);
    const int offY = std::max(0, (outH - gridH) / 2);

    // Compute per-cell normalized luma (with brightness / contrast / gamma)
    const size_t cellCount = static_cast<size_t>(cols) * static_cast<size_t>(rows);
    std::vector<float> luma(cellCount);
    const float invGamma = std::clamp(cfg.gamma, 0.35f, 2.8f);
    for (size_t i = 0; i < cellCount; ++i) {
        float r = srcCellsRgb[i * 3 + 0] / 255.0f;
        float g = srcCellsRgb[i * 3 + 1] / 255.0f;
        float b = srcCellsRgb[i * 3 + 2] / 255.0f;
        float yVal = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        yVal = (yVal - 0.5f) * cfg.contrast + 0.5f + cfg.brightness;
        yVal = clamp01(yVal);
        if (std::fabs(invGamma - 1.0f) > 0.01f) {
            yVal = std::pow(yVal, invGamma);
        }
        luma[i] = yVal;
    }

    static constexpr float kBayer4[4][4] = {
        {0.0f / 16.0f,  8.0f / 16.0f,  2.0f / 16.0f, 10.0f / 16.0f},
        {12.0f / 16.0f, 4.0f / 16.0f, 14.0f / 16.0f,  6.0f / 16.0f},
        {3.0f / 16.0f, 11.0f / 16.0f,  1.0f / 16.0f,  9.0f / 16.0f},
        {15.0f / 16.0f, 7.0f / 16.0f, 13.0f / 16.0f,  5.0f / 16.0f}
    };

    const bool doEdge = cfg.edgeBoost > 0.01f && cols >= 3 && rows >= 3;
    const float minSh = std::clamp(cfg.minShadow, 0.0f, 0.75f);
    const int nGlyphs = atlas.glyphCount;

    for (int cy = 0; cy < rows; ++cy) {
        const int baseY = offY + cy * atlas.cellH;
        if (baseY + atlas.cellH > outH) break;

        for (int cx = 0; cx < cols; ++cx) {
            const int baseX = offX + cx * atlas.cellW;
            if (baseX + atlas.cellW > outW) break;

            const size_t idx = static_cast<size_t>(cy) * cols + cx;
            float val = luma[idx];

            if (doEdge && cx > 0 && cx + 1 < cols && cy > 0 && cy + 1 < rows) {
                float tl = luma[(cy - 1) * cols + (cx - 1)];
                float tc = luma[(cy - 1) * cols + cx];
                float tr = luma[(cy - 1) * cols + (cx + 1)];
                float ml = luma[cy * cols + (cx - 1)];
                float mr = luma[cy * cols + (cx + 1)];
                float bl = luma[(cy + 1) * cols + (cx - 1)];
                float bc = luma[(cy + 1) * cols + cx];
                float br = luma[(cy + 1) * cols + (cx + 1)];
                float gx = -tl + tr - 2.0f * ml + 2.0f * mr - bl + br;
                float gy = -tl - 2.0f * tc - tr + bl + 2.0f * bc + br;
                float edge = clamp01(std::sqrt(gx * gx + gy * gy) * 0.75f);
                val = clamp01(val + cfg.edgeBoost * edge * 0.42f);
            }

            if (cfg.invert) val = 1.0f - val;
            float mapVal = val;
            if (cfg.orderedDither) {
                mapVal = clamp01(mapVal + (kBayer4[cy & 3][cx & 3] - 0.5f) * 0.09f);
            }

            int gi = static_cast<int>(std::round(mapVal * static_cast<float>(nGlyphs - 1)));
            gi = std::clamp(gi, 0, nGlyphs - 1);
            if (gi == 0 && atlas.charset[0] == L' ') continue;

            // Compute foreground (+ optional cell-tinted background for FullColorRich)
            uint8_t cR = fgR, cG = fgG, cB = fgB;
            uint8_t cellBgR = bgR, cellBgG = bgG, cellBgB = bgB;
            float shade = minSh + (1.0f - minSh) * val;

            if (cfg.colorMode == ColorMode::TrueColor || cfg.colorMode == ColorMode::FullColorRich) {
                float r = srcCellsRgb[idx * 3 + 0] / 255.0f;
                float g = srcCellsRgb[idx * 3 + 1] / 255.0f;
                float b = srcCellsRgb[idx * 3 + 2] / 255.0f;
                // Apply user contrast/brightness/gamma directly to RGB while keeping vibrant hue
                float rawL = std::max(0.001f, 0.2126f * r + 0.7152f * g + 0.0722f * b);
                // Mild saturation & brightness compensation so sparse glyphs match original source vibrancy
                float sat = 1.24f;
                float sr = rawL + (r - rawL) * sat;
                float sg = rawL + (g - rawL) * sat;
                float sb = rawL + (b - rawL) * sat;
                float toneScale = (val / rawL) * 1.18f;
                toneScale = std::clamp(toneScale, 0.45f, 2.2f);
                cR = clampByte(static_cast<int>(clamp01(sr * toneScale) * 255.0f));
                cG = clampByte(static_cast<int>(clamp01(sg * toneScale) * 255.0f));
                cB = clampByte(static_cast<int>(clamp01(sb * toneScale) * 255.0f));

                if (cfg.colorMode == ColorMode::FullColorRich) {
                    // Subtle 24% source tint in cell background so colored videos keep full luminance & richness
                    cellBgR = clampByte(static_cast<int>(bgR * 0.76f + clamp01(sr) * 255.0f * 0.24f));
                    cellBgG = clampByte(static_cast<int>(bgG * 0.76f + clamp01(sg) * 255.0f * 0.24f));
                    cellBgB = clampByte(static_cast<int>(bgB * 0.76f + clamp01(sb) * 255.0f * 0.24f));
                }
            } else if (cfg.colorMode == ColorMode::GradientDuotone) {
                float t = clamp01(0.55f * (static_cast<float>(cx) / cols) + 0.45f * (static_cast<float>(cy) / rows));
                float rMix = fgR * (1.0f - t) + fg2R * t;
                float gMix = fgG * (1.0f - t) + fg2G * t;
                float bMix = fgB * (1.0f - t) + fg2B * t;
                cR = clampByte(static_cast<int>(bgR + (rMix - bgR) * shade));
                cG = clampByte(static_cast<int>(bgG + (gMix - bgG) * shade));
                cB = clampByte(static_cast<int>(bgB + (bMix - bgB) * shade));
            } else {
                // LumaShadedMono (matches wallpaper.mp4 smooth highlight/midtone shading!)
                cR = clampByte(static_cast<int>(bgR + (fgR - bgR) * shade));
                cG = clampByte(static_cast<int>(bgG + (fgG - bgG) * shade));
                cB = clampByte(static_cast<int>(bgB + (fgB - bgB) * shade));
            }

            const uint8_t* gp = atlas.glyph(gi);
            for (int py = 0; py < atlas.cellH; ++py) {
                uint8_t* dstRow = dstRgb24 + static_cast<size_t>(baseY + py) * stride + static_cast<size_t>(baseX) * 3;
                const uint8_t* aRow = gp + py * atlas.cellW;
                for (int px = 0; px < atlas.cellW; ++px) {
                    uint8_t a = aRow[px];
                    if (a == 0) {
                        if (cellBgR != bgR || cellBgG != bgG || cellBgB != bgB) {
                            dstRow[px * 3 + 0] = cellBgR;
                            dstRow[px * 3 + 1] = cellBgG;
                            dstRow[px * 3 + 2] = cellBgB;
                        }
                        continue;
                    }
                    if (a >= 250) {
                        dstRow[px * 3 + 0] = cR;
                        dstRow[px * 3 + 1] = cG;
                        dstRow[px * 3 + 2] = cB;
                    } else {
                        uint8_t ia = static_cast<uint8_t>(255 - a);
                        dstRow[px * 3 + 0] = static_cast<uint8_t>((cellBgR * ia + cR * a + 128) >> 8);
                        dstRow[px * 3 + 1] = static_cast<uint8_t>((cellBgG * ia + cG * a + 128) >> 8);
                        dstRow[px * 3 + 2] = static_cast<uint8_t>((cellBgB * ia + cB * a + 128) >> 8);
                    }
                }
            }
        }
    }

    // Optional soft phosphor bloom (fast quarter-res 2-pass blur)
    if (cfg.bloom && outW >= 320 && outH >= 180) {
        const int bw = outW / 4;
        const int bh = outH / 4;
        std::vector<uint8_t> glow(static_cast<size_t>(bw) * bh * 3, 0);
        for (int y = 0; y < bh; ++y) {
            const uint8_t* r0 = dstRgb24 + static_cast<size_t>(y * 4) * stride;
            for (int x = 0; x < bw; ++x) {
                const uint8_t* p = r0 + static_cast<size_t>(x * 4) * 3;
                int dr = std::max(0, static_cast<int>(p[0]) - bgR);
                int dg = std::max(0, static_cast<int>(p[1]) - bgG);
                int db = std::max(0, static_cast<int>(p[2]) - bgB);
                glow[(y * bw + x) * 3 + 0] = static_cast<uint8_t>(dr);
                glow[(y * bw + x) * 3 + 1] = static_cast<uint8_t>(dg);
                glow[(y * bw + x) * 3 + 2] = static_cast<uint8_t>(db);
            }
        }
        std::vector<uint8_t> tmp(glow.size(), 0);
        for (int pass = 0; pass < 2; ++pass) {
            for (int y = 0; y < bh; ++y) {
                for (int x = 1; x + 1 < bw; ++x) {
                    size_t i = static_cast<size_t>(y) * bw + x;
                    for (int ch = 0; ch < 3; ++ch) {
                        tmp[i * 3 + ch] = static_cast<uint8_t>(
                            (glow[(i - 1) * 3 + ch] + 2 * glow[i * 3 + ch] + glow[(i + 1) * 3 + ch]) >> 2);
                    }
                }
            }
            for (int y = 1; y + 1 < bh; ++y) {
                for (int x = 0; x < bw; ++x) {
                    size_t i = static_cast<size_t>(y) * bw + x;
                    for (int ch = 0; ch < 3; ++ch) {
                        glow[i * 3 + ch] = static_cast<uint8_t>(
                            (tmp[(i - bw) * 3 + ch] + 2 * tmp[i * 3 + ch] + tmp[(i + bw) * 3 + ch]) >> 2);
                    }
                }
            }
        }
        for (int y = 0; y < outH; ++y) {
            int gy = std::min(bh - 1, y / 4);
            uint8_t* row = dstRgb24 + static_cast<size_t>(y) * stride;
            const uint8_t* gRow = glow.data() + static_cast<size_t>(gy) * bw * 3;
            for (int x = 0; x < outW; ++x) {
                const uint8_t* gp = gRow + static_cast<size_t>(std::min(bw - 1, x / 4)) * 3;
                row[x * 3 + 0] = clampByte(row[x * 3 + 0] + (gp[0] * 115 >> 8));
                row[x * 3 + 1] = clampByte(row[x * 3 + 1] + (gp[1] * 115 >> 8));
                row[x * 3 + 2] = clampByte(row[x * 3 + 2] + (gp[2] * 115 >> 8));
            }
        }
    }

    // Optional CRT scanlines (darken every 2nd pixel line cleanly)
    if (cfg.scanlines) {
        for (int y = 1; y < outH; y += 2) {
            uint8_t* row = dstRgb24 + static_cast<size_t>(y) * stride;
            for (size_t x = 0; x < stride; ++x) {
                row[x] = static_cast<uint8_t>((row[x] * 194) >> 8);
            }
        }
    }
}

void rgb24ToBgra32(const uint8_t* srcRgb, uint8_t* dstBgra, int w, int h) {
    if (!srcRgb || !dstBgra || w <= 0 || h <= 0) return;
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < n; ++i) {
        dstBgra[i * 4 + 0] = srcRgb[i * 3 + 2]; // B
        dstBgra[i * 4 + 1] = srcRgb[i * 3 + 1]; // G
        dstBgra[i * 4 + 2] = srcRgb[i * 3 + 0]; // R
        dstBgra[i * 4 + 3] = 255;               // A
    }
}

bool renderVideoToMp4(const af::media::FfmpegPaths& ff,
                      const std::wstring& inputPath,
                      const MediaInfo& mediaInfo,
                      const AsciiConfig& cfg,
                      const std::wstring& outMp4Path,
                      const std::wstring& previewJpgPath,
                      std::atomic<bool>& cancelFlag,
                      const std::function<void(const RenderProgress&)>& onProgress,
                      std::string* outError) {
    if (!ff.valid || !mediaInfo.valid) {
        if (outError) *outError = "FFmpeg or input media unavailable";
        return false;
    }

    int outW = 1920, outH = 1080;
    resolveOutputDims(cfg, mediaInfo, outW, outH);
    int cols = 240, rows = 67, cw = 8, ch = 16;
    computeGridDims(cfg, outW, outH, cols, rows, cw, ch);

    double outFps = (cfg.targetFps > 0) ? static_cast<double>(cfg.targetFps) : mediaInfo.fps;
    if (outFps < 1.0) outFps = 30.0;

    int expectedFrames = mediaInfo.durationSec > 0.0
        ? std::max(1, static_cast<int>(std::round(mediaInfo.durationSec * outFps)))
        : std::max(1, mediaInfo.estimatedFrames);

    auto t0 = std::chrono::steady_clock::now();
    if (onProgress) onProgress(RenderProgress{0, expectedFrames, 0.0, 0.0, L"Building glyph atlas..."});

    GlyphAtlas atlas = buildGlyphAtlas(cfg);
    cols = std::max(16, outW / atlas.cellW);
    rows = std::max(12, outH / atlas.cellH);

    af::media::DecodeStream dec;
    if (!dec.open(ff, inputPath, cols, rows, outFps, cfg.fillFrame)) {
        if (outError) *outError = "Failed to open FFmpeg decoder stream";
        return false;
    }

    af::media::EncodeStream enc;
    bool withAudio = cfg.keepAudio && mediaInfo.hasAudio;
    if (!enc.open(ff, outMp4Path, inputPath, withAudio, outW, outH, outFps, cfg.crf)) {
        dec.close();
        if (outError) *outError = "Failed to open FFmpeg encoder stream";
        return false;
    }

    std::vector<uint8_t> cellRgb;
    std::vector<uint8_t> outFrame(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 3);

    bool savedPreview = false;
    int previewPickFrame = std::min(expectedFrames / 4, 45);
    int frameIdx = 0;

    while (!cancelFlag.load()) {
        if (!dec.readFrame(cellRgb)) break;
        renderAsciiFrameRgb24(atlas, cfg, cellRgb.data(), cols, rows, outFrame.data(), outW, outH);

        if (!previewJpgPath.empty() && (!savedPreview && (frameIdx >= previewPickFrame || frameIdx == 0))) {
            if (frameIdx >= previewPickFrame) {
                af::media::saveRgbAsJpeg(ff, outFrame.data(), outW, outH, previewJpgPath);
                savedPreview = true;
            }
        }

        if (!enc.writeFrame(outFrame.data(), outFrame.size())) {
            dec.close();
            enc.abort();
            if (outError) *outError = "FFmpeg encoder write error";
            return false;
        }

        ++frameIdx;
        if (onProgress && (frameIdx == 1 || (frameIdx % 4 == 0))) {
            double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            double rfps = sec > 0.05 ? static_cast<double>(frameIdx) / sec : 0.0;
            onProgress(RenderProgress{frameIdx, std::max(expectedFrames, frameIdx), sec, rfps, L"Rendering ASCII frames..."});
        }
    }

    if (!previewJpgPath.empty() && !savedPreview && frameIdx > 0) {
        af::media::saveRgbAsJpeg(ff, outFrame.data(), outW, outH, previewJpgPath);
    }

    dec.close();
    if (cancelFlag.load()) {
        enc.abort();
        if (outError) *outError = "Render cancelled by user";
        return false;
    }

    if (onProgress) {
        double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        onProgress(RenderProgress{frameIdx, frameIdx, sec, sec > 0.0 ? frameIdx / sec : 0.0, L"Finalizing MP4..."});
    }

    std::string encErr;
    if (!enc.finish(&encErr) || frameIdx == 0) {
        if (outError) *outError = !encErr.empty() ? encErr : "FFmpeg encoder failed";
        return false;
    }
    return true;
}

} // namespace af::render
