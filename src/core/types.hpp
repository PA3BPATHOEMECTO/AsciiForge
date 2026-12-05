#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>

namespace af {

inline std::string toUtf8(const std::wstring& ws) {
    if (ws.empty()) return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return {};
    std::string out(need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), need, nullptr, nullptr);
    return out;
}

inline std::wstring toWide(const std::string& s) {
    if (s.empty()) return {};
    int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (need <= 0) return {};
    std::wstring out(need, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), need);
    return out;
}

enum class Lang : uint8_t { Auto = 0, En, Ru };

enum class AsciiPreset : int {
    SilverTerminal = 0, // Matches wallpaper.mp4 reference: crisp matte #141819 + silver density ASCII
    MatrixPhosphor,     // Deep emerald #060D08 + phosphor neon green + soft bloom
    TrueColorCinema,    // Dark backdrop + full source video colors per glyph
    CyberNeon,          // Deep navy + Cyan-to-Magenta gradient ASCII
    AmberCRT,           // Retro warm phosphor amber + subtle scanlines
    MinimalInk          // Crisp light paper #EBEDE9 + dark charcoal ink
};

enum class ColorMode : int {
    LumaShadedMono = 0,
    TrueColor,       // Vivid source video colors on glyphs over clean backdrop
    FullColorRich,   // Vivid source video colors on glyphs + subtle tinted cell glow (1:1 vibrant look!)
    GradientDuotone
};

enum class CharsetPreset : int {
    ClassicDense = 0, // Crisp ASCII density matching wallpaper.mp4
    Bourke70,
    CleanShort,
    BlockShades,
    BinaryBits,
    Custom
};

enum class OutputResolution : int {
    FHD1080 = 0, // 1920x1080
    QHD1440,     // 2560x1440
    UHD4K,       // 3840x2160
    MatchSource
};

struct AsciiConfig {
    AsciiPreset preset = AsciiPreset::SilverTerminal;
    ColorMode colorMode = ColorMode::LumaShadedMono;
    CharsetPreset charset = CharsetPreset::ClassicDense;
    std::wstring customChars = L" .',:;~+=*!?()1tfjoxauwkqpdbmWX8#M@";
    std::wstring fontName = L"Consolas";

    int cellHeight = 16;          // 8..28 px (at 1080p: 16 -> 240x67 crisp chars)
    float brightness = 0.02f;     // -0.40 .. +0.40
    float contrast = 1.18f;       // 0.50 .. 2.50
    float gamma = 1.00f;          // 0.50 .. 2.20
    float edgeBoost = 0.25f;      // 0.00 .. 1.00 Sobel edge emphasis
    float minShadow = 0.14f;      // subtle readability floor on non-space cells

    uint32_t bgRgb = 0x141819;    // 0xRRGGBB
    uint32_t fgRgb = 0xDCE4E6;    // primary ink
    uint32_t fg2Rgb = 0xFF3C9E;   // secondary duotone ink

    bool scanlines = false;
    bool bloom = false;
    bool invert = false;
    bool orderedDither = false;
    bool keepAudio = true;
    bool fillFrame = true;        // true = Cover (no black bars), false = Fit

    OutputResolution resolution = OutputResolution::FHD1080;
    int targetFps = 30;           // 0 = source, or 24/30/60
    int crf = 16;                 // 14..23
};

inline void applyPreset(AsciiConfig& cfg, AsciiPreset p) {
    cfg.preset = p;
    switch (p) {
        case AsciiPreset::SilverTerminal:
            cfg.colorMode = ColorMode::LumaShadedMono;
            cfg.charset = CharsetPreset::ClassicDense;
            cfg.bgRgb = 0x141819;
            cfg.fgRgb = 0xDCE4E6;
            cfg.fg2Rgb = 0x8EA4AC;
            cfg.contrast = 1.18f;
            cfg.brightness = 0.02f;
            cfg.gamma = 1.00f;
            cfg.edgeBoost = 0.25f;
            cfg.minShadow = 0.14f;
            cfg.scanlines = false;
            cfg.bloom = false;
            cfg.invert = false;
            break;
        case AsciiPreset::MatrixPhosphor:
            cfg.colorMode = ColorMode::LumaShadedMono;
            cfg.charset = CharsetPreset::ClassicDense;
            cfg.bgRgb = 0x060D08;
            cfg.fgRgb = 0x35FF78;
            cfg.fg2Rgb = 0x149C42;
            cfg.contrast = 1.24f;
            cfg.brightness = 0.03f;
            cfg.gamma = 0.95f;
            cfg.edgeBoost = 0.32f;
            cfg.minShadow = 0.12f;
            cfg.scanlines = true;
            cfg.bloom = true;
            cfg.invert = false;
            break;
        case AsciiPreset::TrueColorCinema:
            cfg.colorMode = ColorMode::TrueColor;
            cfg.charset = CharsetPreset::ClassicDense;
            cfg.bgRgb = 0x090C11;
            cfg.fgRgb = 0xFFFFFF;
            cfg.fg2Rgb = 0x3CE8B5;
            cfg.contrast = 1.12f;
            cfg.brightness = 0.04f;
            cfg.gamma = 0.94f;
            cfg.edgeBoost = 0.22f;
            cfg.minShadow = 0.25f;
            cfg.scanlines = false;
            cfg.bloom = true;
            cfg.invert = false;
            break;
        case AsciiPreset::CyberNeon:
            cfg.colorMode = ColorMode::GradientDuotone;
            cfg.charset = CharsetPreset::ClassicDense;
            cfg.bgRgb = 0x090C16;
            cfg.fgRgb = 0x2DF0FF;
            cfg.fg2Rgb = 0xFF3C9E;
            cfg.contrast = 1.22f;
            cfg.brightness = 0.02f;
            cfg.gamma = 0.98f;
            cfg.edgeBoost = 0.34f;
            cfg.minShadow = 0.15f;
            cfg.scanlines = true;
            cfg.bloom = true;
            cfg.invert = false;
            break;
        case AsciiPreset::AmberCRT:
            cfg.colorMode = ColorMode::LumaShadedMono;
            cfg.charset = CharsetPreset::CleanShort;
            cfg.bgRgb = 0x110B05;
            cfg.fgRgb = 0xFFB53D;
            cfg.fg2Rgb = 0xD97706;
            cfg.contrast = 1.20f;
            cfg.brightness = 0.02f;
            cfg.gamma = 1.00f;
            cfg.edgeBoost = 0.24f;
            cfg.minShadow = 0.14f;
            cfg.scanlines = true;
            cfg.bloom = true;
            cfg.invert = false;
            break;
        case AsciiPreset::MinimalInk:
            cfg.colorMode = ColorMode::LumaShadedMono;
            cfg.charset = CharsetPreset::ClassicDense;
            cfg.bgRgb = 0xEAECE8;
            cfg.fgRgb = 0x1A1E21;
            cfg.fg2Rgb = 0x4A5458;
            cfg.contrast = 1.16f;
            cfg.brightness = 0.0f;
            cfg.gamma = 1.05f;
            cfg.edgeBoost = 0.28f;
            cfg.minShadow = 0.10f;
            cfg.scanlines = false;
            cfg.bloom = false;
            cfg.invert = true;
            break;
    }
}

inline std::wstring resolveCharset(const AsciiConfig& cfg) {
    switch (cfg.charset) {
        case CharsetPreset::ClassicDense:
            return L" .',:;~+=*!?()1/\\|tfjzxnucvowkqhdbpmWX8#M@";
        case CharsetPreset::Bourke70:
            return L" .'`^\",:;Il!i><~+_-?][}{1)(|\\/tfjrxnuvczXYUJCLQ0OZmwqpdbkhao*#MW&8%B@$";
        case CharsetPreset::CleanShort:
            return L" .:-=+*#%@";
        case CharsetPreset::BlockShades:
            return L" \u2591\u2592\u2593\u2588";
        case CharsetPreset::BinaryBits:
            return L" .01";
        case CharsetPreset::Custom:
            return cfg.customChars.size() >= 2 ? cfg.customChars : L" .:-=+*#%@";
    }
    return L" .',:;~+=*!?()1tfjoxauwkqpdbmWX8#M@";
}

struct MediaInfo {
    bool valid = false;
    int width = 0;
    int height = 0;
    double fps = 30.0;
    double durationSec = 0.0;
    int estimatedFrames = 0;
    bool hasAudio = false;
    std::string codec;
};

struct WeInfo {
    bool found = false;
    bool running = false;
    std::wstring installDir;
    std::wstring exePath;
    std::wstring projectsDir;
};

struct RenderProgress {
    int currentFrame = 0;
    int totalFrames = 0;
    double elapsedSec = 0.0;
    double renderFps = 0.0;
    std::wstring stage;
};

inline void resolveOutputDims(const AsciiConfig& cfg, const MediaInfo& mi, int& outW, int& outH) {
    switch (cfg.resolution) {
        case OutputResolution::FHD1080: outW = 1920; outH = 1080; break;
        case OutputResolution::QHD1440: outW = 2560; outH = 1440; break;
        case OutputResolution::UHD4K:   outW = 3840; outH = 2160; break;
        case OutputResolution::MatchSource:
            outW = (mi.width >= 320) ? ((mi.width + 1) & ~1) : 1920;
            outH = (mi.height >= 240) ? ((mi.height + 1) & ~1) : 1080;
            break;
    }
}

} // namespace af
