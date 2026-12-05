#pragma once
#include "core/types.hpp"
#include "core/ffmpeg_pipe.hpp"
#include "core/ascii_renderer.hpp"
#include "core/we_integration.hpp"

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace af::ui {

constexpr UINT WM_APP_MEDIA_READY = WM_APP + 101;
constexpr UINT WM_APP_RENDER_PROGRESS = WM_APP + 102;
constexpr UINT WM_APP_RENDER_DONE = WM_APP + 103;
constexpr UINT WM_APP_ENV_REFRESH = WM_APP + 104;

class StudioWindow {
public:
    bool create(HINSTANCE hInst, bool smokeTest = false, const std::wstring& dumpUiPath = {});
    void show();
    void shutdown();
    HWND hwnd() const { return hwnd_; }

    void loadProceduralDemo();
    void loadVideoFile(const std::wstring& path);

private:
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handleMsg(UINT msg, WPARAM wp, LPARAM lp);

    enum class HitAction : int {
        None = 0,
        TitleMinimize,
        TitleMaximize,
        TitleClose,
        ToggleLang,
        InstallFfmpeg,
        BrowseWeDir,
        OpenVideo,
        DemoPreview,
        PlayPause,
        ScrubBar,
        SplitDivider,
        PresetBtn,
        CharsetCycle,
        FontCycle,
        ColorModeCycle,
        PickBgColor,
        PickFgColor,
        ToggleScanlines,
        ToggleBloom,
        ToggleDither,
        ToggleInvert,
        ToggleFill,
        ToggleAudio,
        ToggleAllMonitors,
        CycleResolution,
        CycleFps,
        CycleCrf,
        SliderCellH,
        SliderBright,
        SliderContrast,
        SliderGamma,
        SliderEdge,
        ApplyToWe,
        ExportMp4,
        OpenOutputFolder,
        ReapplyWe
    };

    struct HitZone {
        Gdiplus::RectF rect;
        HitAction action = HitAction::None;
        int param = 0;
        float valMin = 0.0f;
        float valMax = 1.0f;
    };

    struct LayoutMetrics {
        int w = 1280, h = 800;
        float leftX = 18.0f, leftW = 800.0f;
        float rightX = 834.0f, rightW = 404.0f;
        float bodyTop = 64.0f, bodyH = 720.0f;
        float labelX = 32.0f, labelW = 74.0f;
        float titleBoxX = 114.0f, titleBoxW = 300.0f;
        float titleBarTop = 64.0f, titleBarH = 46.0f;
        float demoBtnX = 0.0f, demoBtnW = 84.0f;
        float openBtnX = 0.0f, openBtnW = 142.0f;
        float prevCardY = 120.0f, prevCardH = 450.0f;
        float actY = 580.0f, actH = 108.0f;
    };

    LayoutMetrics computeLayout(int w, int h) const;
    void updateTitleEditRect();
    void ensureBackbuffers(HDC refDc, int w, int h);
    void freeGdiResources();
    void rebuildStaticBgCache(HDC refDc, int w, int h);
    void paint(HDC hdc);
    void ensurePreviewRendered();
    void invalidateAtlas() { atlasDirty_ = true; previewDownsampledDirty_ = true; previewDirty_ = true; }
    void invalidatePreview() { previewDirty_ = true; }

    void openVideoDialog();
    void startRender(bool installToWe);
    void cancelRender();
    void browseWeFolder();
    void installFfmpegWinget();
    void openOutputFolder();
    void reapplyLastToWe();
    std::wstring defaultTitleFromPath(const std::wstring& path) const;
    std::wstring tr(const wchar_t* ru, const wchar_t* en) const;
    void applySliderFromX(const HitZone& hz, int clientX);
    void pickColor(uint32_t& targetRgb);

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND titleEdit_ = nullptr;
    HFONT titleFont_ = nullptr;
    HBRUSH titleBgBrush_ = nullptr;

    // Persistent double-buffering & cached static shader background
    HDC backDc_ = nullptr;
    HBITMAP backBmp_ = nullptr;
    int backW_ = 0, backH_ = 0;

    HDC bgCacheDc_ = nullptr;
    HBITMAP bgCacheBmp_ = nullptr;
    int bgCacheW_ = 0, bgCacheH_ = 0;

    float dpiScale_ = 1.0f;
    bool langRu_ = true;
    bool smokeTest_ = false;
    std::wstring dumpUiPath_;
    int dumpTick_ = 0;
    bool allMonitors_ = true;

    af::media::FfmpegPaths ff_;
    af::WeInfo we_;
    AsciiConfig cfg_;

    std::wstring videoPath_;
    MediaInfo mediaInfo_;
    std::wstring wallpaperTitle_ = L"AsciiForge Neon";
    std::wstring lastOutputMp4_;
    std::wstring lastProjectDir_;

    // Fast 16:9 interactive preview (640x360 = crisp, sub-ms CPU raster)
    static constexpr int kPrevW = 640;
    static constexpr int kPrevH = 360;
    std::vector<std::vector<uint8_t>> previewFrames_;
    std::vector<std::vector<uint8_t>> previewSmallCache_;
    size_t previewIdx_ = 0;
    bool playingPreview_ = true;
    bool isProceduralDemo_ = false;
    float splitRatio_ = 0.32f;

    bool atlasDirty_ = true;
    bool previewDownsampledDirty_ = true;
    bool previewDirty_ = true;
    af::render::GlyphAtlas previewAtlas_;
    std::vector<uint8_t> previewAsciiRgb_;
    std::vector<uint8_t> previewOrigBgra_;
    std::vector<uint8_t> previewAsciiBgra_;
    std::unique_ptr<Gdiplus::Bitmap> origBmp_;
    std::unique_ptr<Gdiplus::Bitmap> asciiBmp_;

    // Background load / render workers
    std::mutex mu_;
    std::atomic<bool> shuttingDown_{false};
    std::atomic<bool> loadingMedia_{false};
    std::atomic<bool> rendering_{false};
    std::atomic<bool> cancelRender_{false};
    RenderProgress renderProg_;
    bool renderOk_ = false;
    std::wstring statusBanner_;
    std::thread loadThread_;
    std::thread renderThread_;

    // Interactive UI state
    std::vector<HitZone> hits_;
    int hoverIdx_ = -1;
    HitAction activeDrag_ = HitAction::None;
    HitZone dragZone_{};
    Gdiplus::RectF viewportRect_{};
};

} // namespace af::ui
