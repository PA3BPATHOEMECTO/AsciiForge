#include "core/types.hpp"
#include "core/ffmpeg_pipe.hpp"
#include "core/ascii_renderer.hpp"
#include "core/we_integration.hpp"

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include <atomic>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

static int g_checks = 0;
#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "CHECK FAILED at line %d: %s\n", __LINE__, #expr); \
        return 1; \
    } \
    ++g_checks; \
} while (0)

int main() {
    Gdiplus::GdiplusStartupInput gpIn{};
    ULONG_PTR gpToken = 0;
    Gdiplus::GdiplusStartup(&gpToken, &gpIn, nullptr);

    // 1. Grid dimensions & presets
    af::AsciiConfig cfg;
    af::applyPreset(cfg, af::AsciiPreset::SilverTerminal);
    int cols = 0, rows = 0, cw = 0, ch = 0;
    af::render::computeGridDims(cfg, 1920, 1080, cols, rows, cw, ch);
    CHECK(cols == 240);
    CHECK(rows == 67);
    CHECK(cw == 8 && ch == 16);
    CHECK(cfg.bgRgb == 0x141819);

    // 2. Glyph Atlas construction
    auto atlas = af::render::buildGlyphAtlas(cfg);
    CHECK(atlas.glyphCount >= 35);
    CHECK(atlas.cellW == 8 && atlas.cellH == 16);
    const uint8_t* spaceG = atlas.glyph(0);
    int spaceSum = 0;
    for (int i = 0; i < atlas.cellW * atlas.cellH; ++i) spaceSum += spaceG[i];
    CHECK(spaceSum == 0);

    const uint8_t* heavyG = atlas.glyph(atlas.glyphCount - 1);
    int heavySum = 0;
    for (int i = 0; i < atlas.cellW * atlas.cellH; ++i) heavySum += heavyG[i];
    CHECK(heavySum > 5000);

    // 3. Single frame render (dark corner -> BG color, bright corner -> bright silver)
    std::vector<uint8_t> cells(static_cast<size_t>(cols) * rows * 3, 0);
    for (int y = 0; y < rows; ++y) {
        for (int x = cols / 2; x < cols; ++x) {
            size_t idx = (static_cast<size_t>(y) * cols + x) * 3;
            cells[idx + 0] = 250;
            cells[idx + 1] = 250;
            cells[idx + 2] = 250;
        }
    }
    std::vector<uint8_t> outRgb(1920ULL * 1080ULL * 3, 0);
    af::render::renderAsciiFrameRgb24(atlas, cfg, cells.data(), cols, rows, outRgb.data(), 1920, 1080);

    // Left dark area pixel stays matte #141819
    CHECK(outRgb[(100 * 1920 + 100) * 3 + 0] == 0x14);
    CHECK(outRgb[(100 * 1920 + 100) * 3 + 1] == 0x18);
    CHECK(outRgb[(100 * 1920 + 100) * 3 + 2] == 0x19);

    // Right bright half has illuminated silver glyph pixels > 140
    int maxBrightR = 0;
    for (int y = 200; y < 232; ++y) {
        for (int x = 1400; x < 1440; ++x) {
            maxBrightR = std::max<int>(maxBrightR, outRgb[(y * 1920 + x) * 3 + 0]);
        }
    }
    CHECK(maxBrightR > 160);

    // 4. Test TrueColor & Scanlines & MinimalInk invert
    af::AsciiConfig tcCfg = cfg;
    af::applyPreset(tcCfg, af::AsciiPreset::TrueColorCinema);
    for (int y = 0; y < rows; ++y) {
        for (int x = 0; x < cols; ++x) {
            size_t idx = (static_cast<size_t>(y) * cols + x) * 3;
            cells[idx + 0] = 240;
            cells[idx + 1] = 40;
            cells[idx + 2] = 60;
        }
    }
    af::render::renderAsciiFrameRgb24(atlas, tcCfg, cells.data(), cols, rows, outRgb.data(), 1920, 1080);
    int peakR = 0, peakG = 0;
    for (int y = 200; y < 232; ++y) {
        for (int x = 200; x < 240; ++x) {
            peakR = std::max<int>(peakR, outRgb[(y * 1920 + x) * 3 + 0]);
            peakG = std::max<int>(peakG, outRgb[(y * 1920 + x) * 3 + 1]);
        }
    }
    CHECK(peakR > peakG + 60);

    // 4b. Test FullColorRich (source colors + subtle tinted background per cell)
    tcCfg.colorMode = af::ColorMode::FullColorRich;
    tcCfg.bloom = false;
    af::render::renderAsciiFrameRgb24(atlas, tcCfg, cells.data(), cols, rows, outRgb.data(), 1920, 1080);
    // Corner pixel inside cell background should reflect red tint above bgRgb (0x09)
    CHECK(outRgb[(200 * 1920 + 200) * 3 + 0] > 0x20);

    // 5. Wallpaper Engine path sanitization, temp staging, & atomic commit
    CHECK(af::we::sanitizeFolderName(L"  My:Cool/Ascii*Test?  ") == L"My_Cool_Ascii_Test_");
    fs::path tmpDir = fs::temp_directory_path() / L"AsciiForgeTestProj";
    fs::remove_all(tmpDir);
    std::wstring stageDir = af::we::createTempStageDir();
    CHECK(fs::exists(stageDir));
    fs::create_directories(tmpDir);
    std::wstring pdir = (tmpDir / L"Cathedral Silver").wstring();
    fs::create_directories(pdir);
    CHECK(af::we::writeVideoProjectJson(pdir, L"Cathedral Silver", L"test.mp4"));
    {
        std::ifstream jf(fs::path(pdir) / L"project.json");
        std::string jtxt((std::istreambuf_iterator<char>(jf)), std::istreambuf_iterator<char>());
        CHECK(jtxt.find("\"type\" : \"video\"") != std::string::npos);
        CHECK(jtxt.find("\"file\" : \"wallpaper.mp4\"") != std::string::npos);
        CHECK(jtxt.find("\"preview\" : \"preview.jpg\"") != std::string::npos);
    }

    // 6. FFmpeg discovery, preview strip extraction, & atomic MP4 render
    auto ff = af::media::findFfmpeg();
    printf("FFmpeg detected: %s\n", ff.valid ? af::toUtf8(ff.ffmpegExe).c_str() : "NO");
    if (ff.valid) {
        fs::path synMp4 = tmpDir / L"synth_in.mp4";
        fs::path stgMp4 = fs::path(stageDir) / L"wallpaper.mp4";
        fs::path stgJpg = fs::path(stageDir) / L"preview.jpg";

        std::wstring genCmd = L"\"" + ff.ffmpegExe + L"\" -y -v error -f lavfi -i testsrc2=size=640x360:rate=30:duration=1.0 -c:v libx264 -pix_fmt yuv420p \"" + synMp4.wstring() + L"\"";
        STARTUPINFOW si{}; si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> cbuf(genCmd.begin(), genCmd.end()); cbuf.push_back(L'\0');
        CHECK(CreateProcessW(nullptr, cbuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
        WaitForSingleObject(pi.hProcess, 15000);
        DWORD gc = 1; GetExitCodeProcess(pi.hProcess, &gc);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        CHECK(gc == 0 && fs::exists(synMp4));

        af::MediaInfo mi = af::media::probeMedia(ff, synMp4.wstring());
        CHECK(mi.valid && mi.width == 640 && mi.height == 360);

        std::vector<std::vector<uint8_t>> strip;
        CHECK(af::media::extractPreviewStrip(ff, synMp4.wstring(), mi.durationSec, 640, 360, true, 6, strip));
        CHECK(!strip.empty());

        std::atomic<bool> cancel{false};
        std::string err;
        int progCalls = 0;
        bool ok = af::render::renderVideoToMp4(ff, synMp4.wstring(), mi, cfg, stgMp4.wstring(), stgJpg.wstring(), cancel,
            [&](const af::RenderProgress&) { ++progCalls; }, &err);
        CHECK(ok);
        CHECK(progCalls > 0);

        std::wstring outProjDir, outMp4Str;
        CHECK(af::we::commitProjectAtomically(stageDir, tmpDir.wstring(), L"Cathedral Silver", L"synth_in.mp4", outProjDir, outMp4Str));
        CHECK(fs::exists(outMp4Str) && fs::file_size(outMp4Str) > 5000);
        CHECK(fs::exists(fs::path(outProjDir) / L"preview.jpg"));
        CHECK(fs::exists(fs::path(outProjDir) / L"project.json"));

        af::MediaInfo outMi = af::media::probeMedia(ff, outMp4Str);
        CHECK(outMi.valid && outMi.width == 1920 && outMi.height == 1080);
    }
    af::we::removeDirQuietly(stageDir);

    fs::remove_all(tmpDir);
    auto we = af::we::detectWallpaperEngine();
    printf("Wallpaper Engine detected: %s (%s)\n", we.found ? "YES" : "NO", af::toUtf8(we.exePath).c_str());

    Gdiplus::GdiplusShutdown(gpToken);
    printf("ALL ASCIIFORGE TESTS PASSED (%d checks)!\n", g_checks);
    return 0;
}
