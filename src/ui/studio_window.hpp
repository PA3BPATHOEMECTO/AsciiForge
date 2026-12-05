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
    bool create(HINSTANCE hInst, bool smokeTest = false);
    void show();
    void shutdown();
    HWND hwnd() const { return hwnd_; }

    // Generates a built-in high-contrast procedural demo frame so preview is alive immediately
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

    void updateTitleEditRect();
    void paint(HDC hdc);
    void paintBackground(Gdiplus::Graphics& g, int w, int h);
    void rebuildAmbientCache(int w, int h);
    void ensurePreviewRendered();
    void invalidateAtlas() { atlasDirty_ = true; previewDirty_ = true; }
    void invalidatePreview() { previewDirty_ = true; }

    void openVideoDialog();
    void startRender(bool installToWe);
    void cancelRender();
    void browseWeFolder();
    void installFfmpegWinget();
    void openOutputFolder();
    std::wstring defaultTitleFromPath(const std::wstring& path) const;
    std::wstring tr(const wchar_t* ru, const wchar_t* en) const;
    void applySliderFromX(const HitZone& hz, int clientX);
    void pickColor(uint32_t& targetRgb);

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND titleEdit_ = nullptr;
    HFONT titleFont_ = nullptr;
    HBRUSH titleBgBrush_ = nullptr;

    float dpiScale_ = 1.0f;
    bool langRu_ = true;
    bool smokeTest_ = false;
    float bgPhase_ = 0.0f;

    af::media::FfmpegPaths ff_;
    af::WeInfo we_;
    AsciiConfig cfg_;

    std::wstring videoPath_;
    MediaInfo mediaInfo_;
    std::wstring wallpaperTitle_ = L"AsciiForge Neon";
    std::wstring lastOutputMp4_;
    std::wstring lastProjectDir_;

    // Preview frames (854x480 RGB24 keyframes)
    static constexpr int kPrevW = 854;
    static constexpr int kPrevH = 480;
    std::vector<std::vector<uint8_t>> previewFrames_;
    size_t previewIdx_ = 0;
    bool playingPreview_ = true;
    bool isProceduralDemo_ = false;
    float splitRatio_ = 0.30f; // Left original / Right ASCII

    bool atlasDirty_ = true;
    bool previewDirty_ = true;
    af::render::GlyphAtlas previewAtlas_;
    std::vector<uint8_t> previewCellRgb_;
    std::vector<uint8_t> previewAsciiRgb_;
    std::vector<uint8_t> previewOrigBgra_;
    std::vector<uint8_t> previewAsciiBgra_;
    std::unique_ptr<Gdiplus::Bitmap> origBmp_;
    std::unique_ptr<Gdiplus::Bitmap> asciiBmp_;

    // Ambient shader background quarter-res buffer
    std::unique_ptr<Gdiplus::Bitmap> bgQuarterBmp_;
    std::vector<uint32_t> bgPixels_;
    int bgQWidth_ = 0;
    int bgQHeight_ = 0;
    float bgLastPhase_ = -1.0f;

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
