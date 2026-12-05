#include "ui/studio_window.hpp"
#include "resource.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

namespace af::ui {

namespace {

constexpr int IDC_TITLE_EDIT = 4001;
constexpr UINT_PTR TIMER_ANIM = 1;

static Gdiplus::Color argb(uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
    return Gdiplus::Color(a, r, g, b);
}

static Gdiplus::Color rgbColor(uint32_t rgb, uint8_t a = 255) {
    return Gdiplus::Color(a, static_cast<uint8_t>((rgb >> 16) & 0xFF),
                          static_cast<uint8_t>((rgb >> 8) & 0xFF),
                          static_cast<uint8_t>(rgb & 0xFF));
}

static void addRoundRectPath(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float rad) {
    float d = std::min({rad * 2.0f, r.Width, r.Height});
    if (d <= 0.5f) {
        path.AddRectangle(r);
        return;
    }
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    path.CloseFigure();
}

static void fillRoundRect(Gdiplus::Graphics& g, const Gdiplus::Brush& br, const Gdiplus::RectF& r, float rad) {
    Gdiplus::GraphicsPath p;
    addRoundRectPath(p, r, rad);
    g.FillPath(&br, &p);
}

static void drawRoundRect(Gdiplus::Graphics& g, const Gdiplus::Pen& pen, const Gdiplus::RectF& r, float rad) {
    Gdiplus::GraphicsPath p;
    addRoundRectPath(p, r, rad);
    g.DrawPath(&pen, &p);
}

static void downsampleAreaRgb(const uint8_t* src, int sw, int sh, uint8_t* dst, int dw, int dh) {
    if (!src || !dst || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    for (int y = 0; y < dh; ++y) {
        int y0 = (y * sh) / dh;
        int y1 = std::min(sh, std::max(y0 + 1, ((y + 1) * sh) / dh));
        for (int x = 0; x < dw; ++x) {
            int x0 = (x * sw) / dw;
            int x1 = std::min(sw, std::max(x0 + 1, ((x + 1) * sw) / dw));
            uint32_t sr = 0, sg = 0, sb = 0, cnt = 0;
            for (int sy = y0; sy < y1; ++sy) {
                const uint8_t* row = src + static_cast<size_t>(sy) * sw * 3;
                for (int sx = x0; sx < x1; ++sx) {
                    sr += row[sx * 3 + 0];
                    sg += row[sx * 3 + 1];
                    sb += row[sx * 3 + 2];
                    ++cnt;
                }
            }
            if (cnt == 0) cnt = 1;
            size_t di = (static_cast<size_t>(y) * dw + x) * 3;
            dst[di + 0] = static_cast<uint8_t>(sr / cnt);
            dst[di + 1] = static_cast<uint8_t>(sg / cnt);
            dst[di + 2] = static_cast<uint8_t>(sb / cnt);
        }
    }
}

static bool isRussianSystemUi() {
    LANGID lid = GetUserDefaultUILanguage();
    return PRIMARYLANGID(lid) == LANG_RUSSIAN;
}

static std::wstring formatDuration(double sec) {
    int total = std::max(0, static_cast<int>(std::round(sec)));
    int m = total / 60;
    int s = total % 60;
    wchar_t buf[32];
    swprintf_s(buf, L"%02d:%02d", m, s);
    return buf;
}

static std::wstring sanitizeAndPickTitle(HWND edit) {
    if (!edit) return L"AsciiForge Wallpaper";
    int len = GetWindowTextLengthW(edit);
    std::wstring txt(len + 1, L'\0');
    GetWindowTextW(edit, txt.data(), len + 1);
    txt.resize(len);
    while (!txt.empty() && txt.back() == L' ') txt.pop_back();
    return txt.empty() ? L"AsciiForge Wallpaper" : txt;
}

} // namespace

std::wstring StudioWindow::tr(const wchar_t* ru, const wchar_t* en) const {
    return langRu_ ? std::wstring(ru) : std::wstring(en);
}

std::wstring StudioWindow::defaultTitleFromPath(const std::wstring& path) const {
    if (path.empty()) return L"AsciiForge Neon";
    std::wstring stem = fs::path(path).stem().wstring();
    if (stem.empty()) return L"AsciiForge Wallpaper";
    return stem + L" ASCII";
}

StudioWindow::LayoutMetrics StudioWindow::computeLayout(int w, int h) const {
    LayoutMetrics m;
    m.w = std::max(640, w);
    m.h = std::max(480, h);
    const float s = dpiScale_;
    const float padOuter = 18.0f * s;
    const float gap = 14.0f * s;

    m.rightW = 408.0f * s;
    m.leftX = padOuter;
    m.leftW = std::max(420.0f * s, static_cast<float>(m.w) - m.rightW - padOuter * 2.0f - gap);
    m.rightX = m.leftX + m.leftW + gap;
    m.bodyTop = 64.0f * s;
    m.bodyH = std::max(380.0f * s, static_cast<float>(m.h) - m.bodyTop - 16.0f * s);

    m.titleBarTop = m.bodyTop;
    m.titleBarH = 46.0f * s;
    m.labelX = m.leftX + 14.0f * s;
    m.labelW = langRu_ ? (72.0f * s) : (44.0f * s);
    m.openBtnW = 142.0f * s;
    m.demoBtnW = 82.0f * s;
    m.openBtnX = m.leftX + m.leftW - 8.0f * s - m.openBtnW;
    m.demoBtnX = m.openBtnX - 8.0f * s - m.demoBtnW;
    m.titleBoxX = m.labelX + m.labelW + 6.0f * s;
    m.titleBoxW = std::max(90.0f * s, m.demoBtnX - 10.0f * s - m.titleBoxX);

    m.actH = 104.0f * s;
    m.prevCardY = m.bodyTop + m.titleBarH + 12.0f * s;
    m.prevCardH = std::max(210.0f * s, m.bodyH - m.titleBarH - 12.0f * s - m.actH - 12.0f * s);
    m.actY = m.prevCardY + m.prevCardH + 12.0f * s;
    return m;
}

bool StudioWindow::create(HINSTANCE hInst, bool smokeTest, const std::wstring& dumpUiPath) {
    hInst_ = hInst;
    smokeTest_ = smokeTest;
    dumpUiPath_ = dumpUiPath;
    langRu_ = isRussianSystemUi();
    applyPreset(cfg_, AsciiPreset::SilverTerminal);

    ff_ = af::media::findFfmpeg();
    we_ = af::we::detectWallpaperEngine();
    statusBanner_ = we_.found
        ? tr(L"Готов к работе • Перетащите видео или нажмите «Выбрать видео»",
             L"Ready • Drag & drop a video or click Open Video")
        : tr(L"Готов • Укажите папку Wallpaper Engine или экспортируйте в MP4",
             L"Ready • Locate Wallpaper Engine or export standalone MP4");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"AsciiForgeStudioWnd";
    RegisterClassExW(&wc);

    HDC screenDc = GetDC(nullptr);
    int dpi = GetDeviceCaps(screenDc, LOGPIXELSX);
    ReleaseDC(nullptr, screenDc);
    dpiScale_ = std::max(1.0f, static_cast<float>(dpi) / 96.0f);

    int winW = static_cast<int>(1280 * dpiScale_);
    int winH = static_cast<int>(820 * dpiScale_);
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    winW = std::min(winW, static_cast<int>(wa.right - wa.left - 24));
    winH = std::min(winH, static_cast<int>(wa.bottom - wa.top - 24));
    int x = wa.left + ((wa.right - wa.left) - winW) / 2;
    int y = wa.top + ((wa.bottom - wa.top) - winH) / 2;

    hwnd_ = CreateWindowExW(
        WS_EX_ACCEPTFILES | WS_EX_APPWINDOW,
        wc.lpszClassName,
        L"AsciiForge Studio",
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN,
        x, y, winW, winH,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd_, 20, &dark, sizeof(dark));
    DWORD corner = 2;
    DwmSetWindowAttribute(hwnd_, 33, &corner, sizeof(corner));

    titleBgBrush_ = CreateSolidBrush(RGB(16, 23, 34));
    titleFont_ = CreateFontW(static_cast<int>(-13 * dpiScale_), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    titleEdit_ = CreateWindowExW(
        0, L"EDIT", wallpaperTitle_.c_str(),
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 200, 22, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TITLE_EDIT)), hInst, nullptr);
    SendMessageW(titleEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont_), TRUE);
    updateTitleEditRect();

    loadProceduralDemo();
    // Gentle 100ms preview playback tick (background is pre-cached, zero CPU lag!)
    SetTimer(hwnd_, TIMER_ANIM, 100, nullptr);
    return true;
}

void StudioWindow::show() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
}

void StudioWindow::freeGdiResources() {
    origBmp_.reset();
    asciiBmp_.reset();
    if (backDc_) { DeleteDC(backDc_); backDc_ = nullptr; }
    if (backBmp_) { DeleteObject(backBmp_); backBmp_ = nullptr; }
    backW_ = backH_ = 0;

    if (bgCacheDc_) { DeleteDC(bgCacheDc_); bgCacheDc_ = nullptr; }
    if (bgCacheBmp_) { DeleteObject(bgCacheBmp_); bgCacheBmp_ = nullptr; }
    bgCacheW_ = bgCacheH_ = 0;
}

void StudioWindow::shutdown() {
    shuttingDown_.store(true);
    cancelRender_.store(true);
    if (hwnd_) KillTimer(hwnd_, TIMER_ANIM);
    if (loadThread_.joinable()) loadThread_.join();
    if (renderThread_.joinable()) renderThread_.join();
    freeGdiResources();
    if (titleFont_) { DeleteObject(titleFont_); titleFont_ = nullptr; }
    if (titleBgBrush_) { DeleteObject(titleBgBrush_); titleBgBrush_ = nullptr; }
}

void StudioWindow::loadProceduralDemo() {
    std::lock_guard<std::mutex> lk(mu_);
    isProceduralDemo_ = true;
    previewFrames_.clear();
    previewSmallCache_.clear();
    previewIdx_ = 0;

    for (int f = 0; f < 16; ++f) {
        std::vector<uint8_t> fr(static_cast<size_t>(kPrevW) * kPrevH * 3);
        float t = static_cast<float>(f) * (6.283185f / 16.0f);
        for (int y = 0; y < kPrevH; ++y) {
            float ny = (static_cast<float>(y) / kPrevH) * 2.0f - 1.0f;
            for (int x = 0; x < kPrevW; ++x) {
                float nx = (static_cast<float>(x) / kPrevW) * 2.0f - 1.0f;
                float ar = nx * (static_cast<float>(kPrevW) / kPrevH);
                float r = std::sqrt(ar * ar + ny * ny);
                float ang = std::atan2(ny, ar);

                float ring = std::exp(-std::pow((r - 0.52f - 0.08f * std::sin(ang * 3.0f + t)) * 6.0f, 2.0f));
                float core = std::exp(-r * r * 5.2f);
                float wave = 0.5f + 0.5f * std::sin(ar * 5.5f - t) * std::cos(ny * 4.5f + t);
                float horizon = ny > 0.25f ? std::exp(-std::pow((ny - 0.55f) * 3.0f, 2.0f)) * (0.4f + 0.6f * std::sin(ar * 18.0f + t)) : 0.0f;

                float cr = 0.08f + 0.85f * ring + 0.55f * core + 0.25f * horizon * wave;
                float cg = 0.12f + 0.62f * ring + 0.90f * core + 0.35f * wave * 0.45f;
                float cb = 0.22f + 0.95f * ring + 0.82f * core + 0.55f * horizon;

                size_t i = (static_cast<size_t>(y) * kPrevW + x) * 3;
                fr[i + 0] = static_cast<uint8_t>(std::clamp(cr * 255.0f, 0.0f, 255.0f));
                fr[i + 1] = static_cast<uint8_t>(std::clamp(cg * 255.0f, 0.0f, 255.0f));
                fr[i + 2] = static_cast<uint8_t>(std::clamp(cb * 255.0f, 0.0f, 255.0f));
            }
        }
        previewFrames_.push_back(std::move(fr));
    }
    previewDownsampledDirty_ = true;
    invalidatePreview();
}

void StudioWindow::updateTitleEditRect() {
    if (!hwnd_ || !titleEdit_) return;
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    LayoutMetrics m = computeLayout(cr.right - cr.left, cr.bottom - cr.top);
    float s = dpiScale_;
    int ex = static_cast<int>(m.titleBoxX + 10.0f * s);
    int ew = static_cast<int>(std::max(40.0f * s, m.titleBoxW - 20.0f * s));
    int eh = static_cast<int>(20.0f * s);
    int ey = static_cast<int>(m.titleBarTop + (m.titleBarH - eh) * 0.5f);
    MoveWindow(titleEdit_, ex, ey, ew, eh, TRUE);
}

void StudioWindow::ensureBackbuffers(HDC refDc, int w, int h) {
    if (w != backW_ || h != backH_) {
        if (backDc_) DeleteDC(backDc_);
        if (backBmp_) DeleteObject(backBmp_);
        backDc_ = CreateCompatibleDC(refDc);
        backBmp_ = CreateCompatibleBitmap(refDc, w, h);
        SelectObject(backDc_, backBmp_);
        backW_ = w;
        backH_ = h;
    }
    if (w != bgCacheW_ || h != bgCacheH_) {
        rebuildStaticBgCache(refDc, w, h);
    }
}

void StudioWindow::rebuildStaticBgCache(HDC refDc, int w, int h) {
    if (bgCacheDc_) DeleteDC(bgCacheDc_);
    if (bgCacheBmp_) DeleteObject(bgCacheBmp_);
    bgCacheDc_ = CreateCompatibleDC(refDc);
    bgCacheBmp_ = CreateCompatibleBitmap(refDc, w, h);
    SelectObject(bgCacheDc_, bgCacheBmp_);
    bgCacheW_ = w;
    bgCacheH_ = h;

    int qw = std::max(64, w / 4);
    int qh = std::max(64, h / 4);
    std::vector<uint32_t> qpix(static_cast<size_t>(qw) * qh);
    for (int y = 0; y < qh; ++y) {
        float ny = static_cast<float>(y) / qh;
        for (int x = 0; x < qw; ++x) {
            float nx = static_cast<float>(x) / qw;
            float w1 = 0.5f + 0.5f * std::sin(nx * 2.8f + std::cos(ny * 2.1f));
            float e1 = std::exp(-((nx - 0.14f) * (nx - 0.14f) + (ny - 0.15f) * (ny - 0.15f)) * 4.5f);
            float e2 = std::exp(-((nx - 0.88f) * (nx - 0.88f) + (ny - 0.82f) * (ny - 0.82f)) * 4.0f);
            float eTop = std::exp(-(ny * ny) * 14.0f) * 0.65f;
            int r = static_cast<int>(7 + 8 * w1 + 32 * e2 + 8 * eTop);
            int g = static_cast<int>(10 + 14 * w1 + 48 * e1 + 16 * e2 + 22 * eTop);
            int b = static_cast<int>(16 + 20 * w1 + 38 * e1 + 58 * e2 + 34 * eTop);
            qpix[static_cast<size_t>(y) * qw + x] =
                (0xFFu << 24) | (std::clamp(r, 0, 255) << 16) | (std::clamp(g, 0, 255) << 8) | std::clamp(b, 0, 255);
        }
    }

    Gdiplus::Bitmap qBmp(qw, qh, qw * 4, PixelFormat32bppARGB, reinterpret_cast<BYTE*>(qpix.data()));
    Gdiplus::Graphics g(bgCacheDc_);
    g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
    g.DrawImage(&qBmp, Gdiplus::Rect(0, 0, w, h), 0, 0, qw, qh, Gdiplus::UnitPixel);

    // Subtle precision architectural grid & intersection ticks
    int step = static_cast<int>(48 * dpiScale_);
    Gdiplus::Pen gridPen(argb(9, 130, 225, 210), 1.0f);
    for (int x = step; x < w; x += step) g.DrawLine(&gridPen, x, 0, x, h);
    for (int y = step; y < h; y += step) g.DrawLine(&gridPen, 0, y, w, y);
    Gdiplus::Pen crossPen(argb(26, 80, 232, 195), 1.0f);
    int cStep = step * 3;
    for (int y = step; y < h; y += cStep) {
        for (int x = step; x < w; x += cStep) {
            g.DrawLine(&crossPen, x - 3, y, x + 3, y);
            g.DrawLine(&crossPen, x, y - 3, x, y + 3);
        }
    }
}

void StudioWindow::ensurePreviewRendered() {
    if (atlasDirty_) {
        AsciiConfig prevCfg = cfg_;
        int outW = 1920, outH = 1080;
        resolveOutputDims(cfg_, mediaInfo_, outW, outH);
        float ratio = static_cast<float>(kPrevW) / static_cast<float>(std::max(640, outW));
        prevCfg.cellHeight = std::max(7, static_cast<int>(std::round(cfg_.cellHeight * ratio * 1.45f)));
        previewAtlas_ = af::render::buildGlyphAtlas(prevCfg);
        atlasDirty_ = false;
        previewDownsampledDirty_ = true;
        previewDirty_ = true;
    }

    int cols = std::max(16, kPrevW / std::max(4, previewAtlas_.cellW));
    int rows = std::max(12, kPrevH / std::max(6, previewAtlas_.cellH));

    std::vector<uint8_t> srcFrame;
    std::vector<uint8_t> smallFrame;
    size_t idx = 0;

    {
        std::lock_guard<std::mutex> lk(mu_);
        if (previewFrames_.empty()) return;
        idx = std::min(previewIdx_, previewFrames_.size() - 1);

        if (previewDownsampledDirty_ || previewSmallCache_.size() != previewFrames_.size()) {
            previewSmallCache_.resize(previewFrames_.size());
            for (size_t i = 0; i < previewFrames_.size(); ++i) {
                previewSmallCache_[i].resize(static_cast<size_t>(cols) * rows * 3);
                downsampleAreaRgb(previewFrames_[i].data(), kPrevW, kPrevH, previewSmallCache_[i].data(), cols, rows);
            }
            previewDownsampledDirty_ = false;
            previewDirty_ = true;
        }
        if (!previewDirty_) return;
        srcFrame = previewFrames_[idx];
        smallFrame = previewSmallCache_[idx];
    }

    previewAsciiRgb_.resize(static_cast<size_t>(kPrevW) * kPrevH * 3);
    af::render::renderAsciiFrameRgb24(previewAtlas_, cfg_, smallFrame.data(), cols, rows, previewAsciiRgb_.data(), kPrevW, kPrevH);

    if (previewOrigBgra_.size() != static_cast<size_t>(kPrevW) * kPrevH * 4) {
        previewOrigBgra_.resize(static_cast<size_t>(kPrevW) * kPrevH * 4);
        origBmp_.reset();
    }
    if (previewAsciiBgra_.size() != static_cast<size_t>(kPrevW) * kPrevH * 4) {
        previewAsciiBgra_.resize(static_cast<size_t>(kPrevW) * kPrevH * 4);
        asciiBmp_.reset();
    }
    af::render::rgb24ToBgra32(srcFrame.data(), previewOrigBgra_.data(), kPrevW, kPrevH);
    af::render::rgb24ToBgra32(previewAsciiRgb_.data(), previewAsciiBgra_.data(), kPrevW, kPrevH);

    if (!origBmp_) {
        origBmp_ = std::make_unique<Gdiplus::Bitmap>(kPrevW, kPrevH, kPrevW * 4, PixelFormat32bppARGB, previewOrigBgra_.data());
    }
    if (!asciiBmp_) {
        asciiBmp_ = std::make_unique<Gdiplus::Bitmap>(kPrevW, kPrevH, kPrevW * 4, PixelFormat32bppARGB, previewAsciiBgra_.data());
    }
    previewDirty_ = false;
}

void StudioWindow::paint(HDC hdc) {
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    int w = std::max(1, static_cast<int>(cr.right - cr.left));
    int h = std::max(1, static_cast<int>(cr.bottom - cr.top));

    ensureBackbuffers(hdc, w, h);
    BitBlt(backDc_, 0, 0, w, h, bgCacheDc_, 0, 0, SRCCOPY);

    {
        Gdiplus::Graphics g(backDc_);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        hits_.clear();
        const float s = dpiScale_;
        const LayoutMetrics m = computeLayout(w, h);
        ensurePreviewRendered();

        auto addHit = [&](const Gdiplus::RectF& r, HitAction act, int param = 0, float vmin = 0.0f, float vmax = 1.0f) -> int {
            int idx = static_cast<int>(hits_.size());
            hits_.push_back(HitZone{r, act, param, vmin, vmax});
            return idx;
        };

        const Gdiplus::Color cAccent = argb(255, 62, 232, 181);
        const Gdiplus::Color cCyan = argb(255, 56, 189, 248);
        const Gdiplus::Color cText = argb(255, 240, 245, 250);
        const Gdiplus::Color cMuted = argb(255, 148, 164, 180);
        const Gdiplus::Color cGlass = argb(214, 16, 21, 30);
        const Gdiplus::Color cSubGlass = argb(232, 14, 20, 30);
        const Gdiplus::Color cBorder = argb(42, 255, 255, 255);

        auto drawLuxGlass = [&](const Gdiplus::RectF& r, float rad) {
            Gdiplus::RectF shR(r.X + 1.0f, r.Y + 3.0f * s, r.Width, r.Height);
            fillRoundRect(g, Gdiplus::SolidBrush(argb(72, 0, 0, 0)), shR, rad);
            Gdiplus::LinearGradientBrush bgGrad(r, argb(226, 22, 29, 43), argb(236, 11, 15, 23), 90.0f);
            fillRoundRect(g, bgGrad, r, rad);
            drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), r, rad);
            // Specular top glass edge rim highlight
            Gdiplus::RectF specR(r.X + rad, r.Y + 0.5f, std::max(10.0f, r.Width - rad * 2.0f), 1.5f);
            Gdiplus::LinearGradientBrush specBr(Gdiplus::PointF(specR.X, specR.Y), Gdiplus::PointF(specR.X + specR.Width, specR.Y),
                                                argb(10, 255, 255, 255), argb(10, 255, 255, 255));
            Gdiplus::Color cols[3] = {argb(8, 255, 255, 255), argb(105, 185, 248, 232), argb(8, 255, 255, 255)};
            Gdiplus::REAL pos[3] = {0.0f, 0.5f, 1.0f};
            specBr.SetInterpolationColors(cols, pos, 3);
            Gdiplus::Pen specPen(&specBr, 1.1f);
            g.DrawLine(&specPen, specR.X, r.Y + 1.0f, specR.X + specR.Width, r.Y + 1.0f);
        };

        Gdiplus::Font fLogo(L"Segoe UI", 16.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fH2(L"Segoe UI", 13.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fCap(L"Segoe UI", 10.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fBody(L"Segoe UI", 12.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fSmall(L"Segoe UI", 11.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fMono(L"Consolas", 11.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

        Gdiplus::StringFormat sfL; sfL.SetAlignment(Gdiplus::StringAlignmentNear); sfL.SetLineAlignment(Gdiplus::StringAlignmentCenter); sfL.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter); sfL.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        Gdiplus::StringFormat sfC; sfC.SetAlignment(Gdiplus::StringAlignmentCenter); sfC.SetLineAlignment(Gdiplus::StringAlignmentCenter); sfC.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter); sfC.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        Gdiplus::StringFormat sfR; sfR.SetAlignment(Gdiplus::StringAlignmentFar); sfR.SetLineAlignment(Gdiplus::StringAlignmentCenter); sfR.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter); sfR.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        Gdiplus::SolidBrush brText(cText), brMuted(cMuted), brAccent(cAccent), brDark(argb(255, 10, 14, 20));

        // =====================================================================
        // 1. TOP CUSTOM TITLEBAR (56px, glowing emblem + PRO tag + dynamic pills)
        // =====================================================================
        Gdiplus::RectF haloR(15.0f * s, 9.0f * s, 38.0f * s, 38.0f * s);
        fillRoundRect(g, Gdiplus::SolidBrush(argb(38, 62, 232, 181)), haloR, 11.0f * s);
        Gdiplus::RectF badgeR(18.0f * s, 12.0f * s, 32.0f * s, 32.0f * s);
        Gdiplus::LinearGradientBrush brLogo(badgeR, cAccent, cCyan, 45.0f);
        fillRoundRect(g, brLogo, badgeR, 8.0f * s);
        g.DrawString(L">_", -1, &fMono, badgeR, &sfC, &brDark);
        g.DrawString(L"AsciiForge", -1, &fLogo, Gdiplus::RectF(58.0f * s, 10.0f * s, 92.0f * s, 24.0f * s), &sfL, &brText);
        Gdiplus::RectF proTag(152.0f * s, 14.0f * s, 44.0f * s, 16.0f * s);
        fillRoundRect(g, Gdiplus::SolidBrush(argb(34, 62, 232, 181)), proTag, 5.0f * s);
        drawRoundRect(g, Gdiplus::Pen(argb(95, 62, 232, 181), 1.0f), proTag, 5.0f * s);
        g.DrawString(L"PRO", -1, &fCap, proTag, &sfC, &brAccent);
        g.DrawString(L"Wallpaper Engine ASCII Studio", -1, &fSmall, Gdiplus::RectF(58.0f * s, 31.0f * s, 240.0f * s, 16.0f * s), &sfL, &brMuted);

        float wcX = w - 122.0f * s;
        for (int b = 0; b < 3; ++b) {
            Gdiplus::RectF br(wcX + b * 36.0f * s, 13.0f * s, 30.0f * s, 28.0f * s);
            HitAction act = (b == 0) ? HitAction::TitleMinimize : (b == 1 ? HitAction::TitleMaximize : HitAction::TitleClose);
            int hi = addHit(br, act);
            bool hov = (hoverIdx_ == hi);
            if (hov) {
                Gdiplus::SolidBrush hb(b == 2 ? argb(220, 239, 68, 68) : argb(40, 255, 255, 255));
                fillRoundRect(g, hb, br, 7.0f * s);
            }
            const wchar_t* sym = (b == 0) ? L"—" : (b == 1 ? L"□" : L"✕");
            Gdiplus::SolidBrush sb(hov ? cText : cMuted);
            g.DrawString(sym, -1, &fBody, br, &sfC, &sb);
        }

        float pillRight = wcX - 16.0f * s;
        auto drawPill = [&](const std::wstring& txt, Gdiplus::Color col, HitAction act) {
            Gdiplus::RectF mb{};
            g.MeasureString(txt.c_str(), -1, &fSmall, Gdiplus::PointF(0, 0), &mb);
            float pw = mb.Width + 24.0f * s;
            pillRight -= pw;
            Gdiplus::RectF pr(pillRight, 14.0f * s, pw, 26.0f * s);
            int hi = addHit(pr, act);
            bool hov = (hoverIdx_ == hi);
            fillRoundRect(g, Gdiplus::SolidBrush(argb(hov ? 48 : 26, col.GetR(), col.GetG(), col.GetB())), pr, 13.0f * s);
            drawRoundRect(g, Gdiplus::Pen(argb(100, col.GetR(), col.GetG(), col.GetB()), 1.0f), pr, 13.0f * s);
            Gdiplus::SolidBrush tb(col);
            g.DrawString(txt.c_str(), -1, &fSmall, pr, &sfC, &tb);
            pillRight -= 8.0f * s;
        };
        drawPill(langRu_ ? L"RU" : L"EN", cText, HitAction::ToggleLang);
        drawPill(ff_.valid ? L"● FFmpeg OK" : tr(L"↓ Установить FFmpeg", L"↓ Install FFmpeg"),
                 ff_.valid ? cAccent : argb(255, 248, 113, 113), HitAction::InstallFfmpeg);
        drawPill(we_.found ? tr(L"● Wallpaper Engine ✓", L"● Wallpaper Engine ✓")
                           : tr(L"◈ Указать Wallpaper Engine", L"◈ Locate Wallpaper Engine"),
                 we_.found ? cCyan : argb(255, 251, 191, 36), HitAction::BrowseWeDir);

        Gdiplus::LinearGradientBrush sepBr(Gdiplus::PointF(18.0f * s, 54.0f * s), Gdiplus::PointF(static_cast<float>(w) - 18.0f * s, 54.0f * s),
                                           argb(4, 62, 232, 181), argb(4, 56, 189, 248));
        Gdiplus::Color sepCols[3] = {argb(4, 62, 232, 181), argb(85, 62, 232, 181), argb(4, 56, 189, 248)};
        Gdiplus::REAL sepPos[3] = {0.0f, 0.5f, 1.0f};
        sepBr.SetInterpolationColors(sepCols, sepPos, 3);
        Gdiplus::Pen sepPen(&sepBr, 1.2f);
        g.DrawLine(&sepPen, 18.0f * s, 54.0f * s, static_cast<float>(w) - 18.0f * s, 54.0f * s);

        // =====================================================================
        // 2. TOP BAR (Title input + Demo + Open Video — clean non-overlapping!)
        // =====================================================================
        Gdiplus::RectF topCard(m.leftX, m.titleBarTop, m.leftW, m.titleBarH);
        drawLuxGlass(topCard, 12.0f * s);

        g.DrawString(tr(L"Название:", L"Title:").c_str(), -1, &fSmall,
                     Gdiplus::RectF(m.labelX, m.titleBarTop, m.labelW, m.titleBarH), &sfL, &brMuted);

        // Recessed box strictly around titleEdit_
        Gdiplus::RectF titleBoxR(m.titleBoxX, m.titleBarTop + 8.0f * s, m.titleBoxW, m.titleBarH - 16.0f * s);
        fillRoundRect(g, Gdiplus::SolidBrush(cSubGlass), titleBoxR, 8.0f * s);
        drawRoundRect(g, Gdiplus::Pen(argb(48, 255, 255, 255), 1.0f), titleBoxR, 8.0f * s);

        Gdiplus::RectF demoBtnR(m.demoBtnX, m.titleBarTop + 8.0f * s, m.demoBtnW, m.titleBarH - 16.0f * s);
        int demoHi = addHit(demoBtnR, HitAction::DemoPreview);
        fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == demoHi ? argb(42, 255, 255, 255) : argb(20, 255, 255, 255)), demoBtnR, 8.0f * s);
        drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), demoBtnR, 8.0f * s);
        g.DrawString(tr(L"✦ Демо", L"✦ Demo").c_str(), -1, &fSmall, demoBtnR, &sfC, &brMuted);

        Gdiplus::RectF openBtnR(m.openBtnX, m.titleBarTop + 8.0f * s, m.openBtnW, m.titleBarH - 16.0f * s);
        int openHi = addHit(openBtnR, HitAction::OpenVideo);
        fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == openHi ? argb(65, 56, 189, 248) : argb(36, 56, 189, 248)), openBtnR, 8.0f * s);
        drawRoundRect(g, Gdiplus::Pen(argb(125, 56, 189, 248), 1.0f), openBtnR, 8.0f * s);
        g.DrawString(tr(L"+ Выбрать видео", L"+ Open Video").c_str(), -1, &fSmall, openBtnR, &sfC, &brText);

        // =====================================================================
        // 3. INTERACTIVE SPLIT-COMPARE PREVIEW VIEWPORT
        // =====================================================================
        Gdiplus::RectF prevCard(m.leftX, m.prevCardY, m.leftW, m.prevCardH);
        drawLuxGlass(prevCard, 14.0f * s);

        const float pad = 14.0f * s;
        const float ctrlBarH = 40.0f * s;
        float availW = prevCard.Width - pad * 2.0f;
        float availH = prevCard.Height - pad * 1.5f - ctrlBarH;
        float vpW = availW;
        float vpH = vpW * (9.0f / 16.0f);
        if (vpH > availH) {
            vpH = availH;
            vpW = vpH * (16.0f / 9.0f);
        }
        float vpX = prevCard.X + (prevCard.Width - vpW) * 0.5f;
        float vpY = prevCard.Y + pad + (availH - vpH) * 0.5f;
        viewportRect_ = Gdiplus::RectF(vpX, vpY, vpW, vpH);

        if (origBmp_ && asciiBmp_) {
            float splitX = vpX + vpW * std::clamp(splitRatio_, 0.0f, 1.0f);

            g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
            g.SetClip(Gdiplus::RectF(splitX, vpY, (vpX + vpW) - splitX, vpH));
            g.DrawImage(asciiBmp_.get(), viewportRect_, 0.0f, 0.0f, static_cast<float>(kPrevW), static_cast<float>(kPrevH), Gdiplus::UnitPixel);

            g.SetClip(Gdiplus::RectF(vpX, vpY, splitX - vpX, vpH));
            g.DrawImage(origBmp_.get(), viewportRect_, 0.0f, 0.0f, static_cast<float>(kPrevW), static_cast<float>(kPrevH), Gdiplus::UnitPixel);
            g.ResetClip();

            drawRoundRect(g, Gdiplus::Pen(argb(70, 255, 255, 255), 1.0f), viewportRect_, 6.0f * s);

            Gdiplus::Pen divGlowPen(argb(54, 62, 232, 181), 6.0f);
            g.DrawLine(&divGlowPen, splitX, vpY, splitX, vpY + vpH);
            Gdiplus::Pen divPen(cAccent, 2.0f);
            g.DrawLine(&divPen, splitX, vpY, splitX, vpY + vpH);
            Gdiplus::RectF handleR(splitX - 14.0f * s, vpY + vpH * 0.5f - 18.0f * s, 28.0f * s, 36.0f * s);
            addHit(Gdiplus::RectF(vpX, vpY, vpW, vpH), HitAction::SplitDivider, 0, 0.0f, 1.0f);
            fillRoundRect(g, Gdiplus::SolidBrush(argb(240, 14, 20, 28)), handleR, 10.0f * s);
            drawRoundRect(g, Gdiplus::Pen(cAccent, 1.5f), handleR, 10.0f * s);
            g.DrawString(L"⇄", -1, &fBody, handleR, &sfC, &brAccent);

            Gdiplus::RectF bLeft(vpX + 10.0f * s, vpY + 10.0f * s, 86.0f * s, 22.0f * s);
            fillRoundRect(g, Gdiplus::SolidBrush(argb(190, 10, 14, 20)), bLeft, 6.0f * s);
            drawRoundRect(g, Gdiplus::Pen(argb(36, 255, 255, 255), 1.0f), bLeft, 6.0f * s);
            g.DrawString(isProceduralDemo_ ? L"DEMO IN" : L"ORIGINAL", -1, &fSmall, bLeft, &sfC, &brMuted);

            const wchar_t* outTag = (cfg_.colorMode == ColorMode::TrueColor) ? L"ASCII • COLOR"
                                  : (cfg_.colorMode == ColorMode::FullColorRich ? L"ASCII • RICH COLOR"
                                  : (cfg_.colorMode == ColorMode::GradientDuotone ? L"ASCII • DUOTONE" : L"ASCII OUTPUT"));
            Gdiplus::RectF bRight(vpX + vpW - 134.0f * s, vpY + 10.0f * s, 124.0f * s, 22.0f * s);
            fillRoundRect(g, Gdiplus::SolidBrush(argb(190, 10, 14, 20)), bRight, 6.0f * s);
            drawRoundRect(g, Gdiplus::Pen(argb(65, 62, 232, 181), 1.0f), bRight, 6.0f * s);
            g.DrawString(outTag, -1, &fSmall, bRight, &sfC, &brAccent);
        }

        // Control strip inside bottom of Preview Card
        float cbY = prevCard.Y + prevCard.Height - ctrlBarH;
        Gdiplus::RectF playR(prevCard.X + 14.0f * s, cbY + 6.0f * s, 32.0f * s, 26.0f * s);
        int playHi = addHit(playR, HitAction::PlayPause);
        fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == playHi ? argb(52, 62, 232, 181) : argb(26, 255, 255, 255)), playR, 7.0f * s);
        g.DrawString(playingPreview_ ? L"⏸" : L"▶", -1, &fSmall, playR, &sfC, &brText);

        std::wstring metaTxt;
        if (!videoPath_.empty() && mediaInfo_.valid) {
            wchar_t mb[128];
            swprintf_s(mb, L"%dx%d • %.0f FPS • %s", mediaInfo_.width, mediaInfo_.height, mediaInfo_.fps,
                       formatDuration(mediaInfo_.durationSec).c_str());
            metaTxt = mb;
        } else {
            metaTxt = tr(L"Перетащите видео в окно", L"Drag & drop video here");
        }
        float metaW = 210.0f * s;
        g.DrawString(metaTxt.c_str(), -1, &fSmall,
                     Gdiplus::RectF(prevCard.X + prevCard.Width - metaW - 14.0f * s, cbY + 2.0f * s, metaW, ctrlBarH - 6.0f * s), &sfR, &brMuted);

        float scrubX = playR.X + playR.Width + 14.0f * s;
        float scrubW = std::max(80.0f * s, prevCard.X + prevCard.Width - metaW - 28.0f * s - scrubX);
        Gdiplus::RectF scrubHit(scrubX, cbY + 6.0f * s, scrubW, 26.0f * s);
        addHit(scrubHit, HitAction::ScrubBar, 0, 0.0f, 1.0f);
        Gdiplus::RectF trackR(scrubX, cbY + 17.0f * s, scrubW, 4.0f * s);
        fillRoundRect(g, Gdiplus::SolidBrush(argb(42, 255, 255, 255)), trackR, 2.0f * s);

        RenderProgress progCopy;
        std::wstring bannerCopy;
        size_t pfCount = 0;
        size_t pfIdx = 0;
        {
            std::lock_guard<std::mutex> lk(mu_);
            progCopy = renderProg_;
            bannerCopy = statusBanner_;
            pfCount = previewFrames_.size();
            pfIdx = previewIdx_;
        }

        float frac = pfCount > 1 ? static_cast<float>(pfIdx) / static_cast<float>(pfCount - 1) : 0.0f;
        Gdiplus::RectF fillR(scrubX, cbY + 17.0f * s, std::max(4.0f * s, scrubW * frac), 4.0f * s);
        fillRoundRect(g, Gdiplus::SolidBrush(cAccent), fillR, 2.0f * s);
        float knobX = scrubX + scrubW * frac;
        g.FillEllipse(&brAccent, knobX - 5.5f * s, cbY + 13.5f * s, 11.0f * s, 11.0f * s);

        // =====================================================================
        // 4. BOTTOM ACTION & RENDER PROGRESS DOCK
        // =====================================================================
        Gdiplus::RectF actCard(m.leftX, m.actY, m.leftW, m.actH);
        drawLuxGlass(actCard, 14.0f * s);

        std::wstring statusLine = bannerCopy;
        float pctDone = 0.0f;
        if (rendering_.load() && progCopy.totalFrames > 0) {
            pctDone = std::clamp(static_cast<float>(progCopy.currentFrame) / progCopy.totalFrames, 0.0f, 1.0f);
            wchar_t pb[160];
            swprintf_s(pb, L"%s %d/%d (%.0f%%) • %.0f FPS • %.1fs",
                       progCopy.stage.c_str(), progCopy.currentFrame, progCopy.totalFrames,
                       pctDone * 100.0f, progCopy.renderFps, progCopy.elapsedSec);
            statusLine = pb;
        } else if (renderOk_) {
            pctDone = 1.0f;
        }

        g.DrawString(statusLine.c_str(), -1, &fSmall,
                     Gdiplus::RectF(m.leftX + 14.0f * s, m.actY + 8.0f * s, m.leftW - 28.0f * s, 20.0f * s), &sfL,
                     renderOk_ ? &brAccent : &brText);

        Gdiplus::RectF pTrack(m.leftX + 14.0f * s, m.actY + 32.0f * s, m.leftW - 28.0f * s, 6.0f * s);
        fillRoundRect(g, Gdiplus::SolidBrush(argb(35, 255, 255, 255)), pTrack, 3.0f * s);
        if (pctDone > 0.005f) {
            Gdiplus::RectF pFill(pTrack.X, pTrack.Y, pTrack.Width * pctDone, pTrack.Height);
            Gdiplus::LinearGradientBrush pg(pFill, cAccent, cCyan, 0.0f);
            fillRoundRect(g, pg, pFill, 3.0f * s);
        }

        float btnY = m.actY + 48.0f * s;
        float btnH = 42.0f * s;
        bool isRend = rendering_.load();
        bool showFld = (!lastProjectDir_.empty() && !isRend);
        bool showReapply = (showFld && we_.found);
        float fldW = showFld ? (94.0f * s) : 0.0f;
        float reapW = showReapply ? (98.0f * s) : 0.0f;
        float expW = showFld ? (130.0f * s) : (164.0f * s);
        float rightBtnsTotal = expW + (showReapply ? reapW + 8.0f * s : 0.0f) + (showFld ? fldW + 8.0f * s : 0.0f);
        float mainBtnW = std::max(180.0f * s, m.leftW - 28.0f * s - rightBtnsTotal - 10.0f * s);

        Gdiplus::RectF mainBtn(m.leftX + 14.0f * s, btnY, mainBtnW, btnH);
        int mainHi = addHit(mainBtn, HitAction::ApplyToWe);

        if (isRend) {
            fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == mainHi ? argb(230, 239, 68, 68) : argb(190, 220, 38, 38)), mainBtn, 10.0f * s);
            g.DrawString(tr(L"✕ Отменить рендер", L"✕ Cancel Render").c_str(), -1, &fH2, mainBtn, &sfC, &brText);
        } else {
            Gdiplus::RectF btnHalo(mainBtn.X - 1.5f, mainBtn.Y - 1.5f, mainBtn.Width + 3.0f, mainBtn.Height + 3.0f);
            fillRoundRect(g, Gdiplus::SolidBrush(argb(hoverIdx_ == mainHi ? 65 : 35, 62, 232, 181)), btnHalo, 11.5f * s);
            Gdiplus::LinearGradientBrush grad(mainBtn,
                hoverIdx_ == mainHi ? argb(255, 86, 248, 198) : cAccent,
                hoverIdx_ == mainHi ? argb(255, 82, 212, 255) : cCyan, 15.0f);
            fillRoundRect(g, grad, mainBtn, 10.0f * s);
            Gdiplus::Pen topRim(argb(115, 255, 255, 255), 1.0f);
            g.DrawLine(&topRim, mainBtn.X + 10.0f * s, mainBtn.Y + 1.0f, mainBtn.X + mainBtn.Width - 10.0f * s, mainBtn.Y + 1.0f);
            g.DrawString(we_.found ? tr(L"⚡ Создать и поставить в WE", L"⚡ Generate & Apply in WE").c_str()
                                   : tr(L"⚡ Создать проект обоев", L"⚡ Generate WE Project").c_str(),
                         -1, &fH2, mainBtn, &sfC, &brDark);
        }

        float curX = mainBtn.X + mainBtn.Width + 10.0f * s;
        Gdiplus::RectF expBtn(curX, btnY, expW, btnH);
        int expHi = addHit(expBtn, HitAction::ExportMp4);
        fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == expHi ? argb(46, 255, 255, 255) : argb(24, 255, 255, 255)), expBtn, 10.0f * s);
        drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), expBtn, 10.0f * s);
        g.DrawString(tr(L"↓ Экспорт MP4", L"↓ Export MP4").c_str(), -1, &fSmall, expBtn, &sfC, &brText);
        curX += expW + 8.0f * s;

        if (showReapply) {
            Gdiplus::RectF reapBtn(curX, btnY, reapW, btnH);
            int rHi = addHit(reapBtn, HitAction::ReapplyWe);
            fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == rHi ? argb(52, 56, 189, 248) : argb(28, 56, 189, 248)), reapBtn, 10.0f * s);
            drawRoundRect(g, Gdiplus::Pen(argb(110, 56, 189, 248), 1.0f), reapBtn, 10.0f * s);
            g.DrawString(tr(L"▶ В WE", L"▶ Apply").c_str(), -1, &fSmall, reapBtn, &sfC, &brText);
            curX += reapW + 8.0f * s;
        }

        if (showFld) {
            Gdiplus::RectF fldBtn(curX, btnY, fldW, btnH);
            int fldHi = addHit(fldBtn, HitAction::OpenOutputFolder);
            fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == fldHi ? argb(46, 255, 255, 255) : argb(24, 255, 255, 255)), fldBtn, 10.0f * s);
            drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), fldBtn, 10.0f * s);
            g.DrawString(tr(L"↗ Папка", L"↗ Folder").c_str(), -1, &fSmall, fldBtn, &sfC, &brText);
        }

        // =====================================================================
        // 5. RIGHT CONTROL DOCK (Balanced grouped glass sub-cards, zero overlap)
        // =====================================================================
        Gdiplus::RectF dockR(m.rightX, m.bodyTop, m.rightW, m.bodyH);
        drawLuxGlass(dockR, 14.0f * s);

        float rx = m.rightX + 12.0f * s;
        float rw = m.rightW - 24.0f * s;
        float ry = m.bodyTop + 10.0f * s;
        const float minDockContent = 660.0f * s;
        const float extraPerGap = std::clamp((m.bodyH - minDockContent) / 5.0f, 0.0f, 16.0f * s);
        const float cardGap = 6.5f * s + extraPerGap;

        auto drawSubCard = [&](float ch, const wchar_t* titleRu, const wchar_t* titleEn) -> float {
            Gdiplus::RectF sr(rx, ry, rw, ch);
            fillRoundRect(g, Gdiplus::SolidBrush(cSubGlass), sr, 10.0f * s);
            drawRoundRect(g, Gdiplus::Pen(argb(30, 255, 255, 255), 1.0f), sr, 10.0f * s);
            Gdiplus::RectF barR(rx + 10.0f * s, ry + 8.5f * s, 3.0f * s, 10.5f * s);
            fillRoundRect(g, Gdiplus::SolidBrush(cAccent), barR, 1.5f * s);
            g.DrawString(tr(titleRu, titleEn).c_str(), -1, &fCap,
                         Gdiplus::RectF(rx + 18.0f * s, ry + 6.0f * s, rw - 28.0f * s, 16.0f * s), &sfL, &brMuted);
            float innerTop = ry + 24.0f * s;
            ry += ch + cardGap;
            return innerTop;
        };

        const float irx = rx + 10.0f * s;
        const float irw = rw - 20.0f * s;
        float pBtnW = (irw - 8.0f * s) * 0.5f;

        // Group 1: Style Presets (3 rows -> 126px)
        {
            float iy = drawSubCard(126.0f * s, L"СТИЛЬ ASCII", L"ASCII PRESET");
            struct PItem { AsciiPreset id; const wchar_t* ru; const wchar_t* en; uint32_t dot1; uint32_t dot2; bool rgbTri; };
            static constexpr PItem kPresets[] = {
                {AsciiPreset::SilverTerminal,  L"Silver Term", L"Silver Term", 0x141819, 0xDCE4E6, false},
                {AsciiPreset::MatrixPhosphor,  L"Matrix Neon", L"Matrix Neon", 0x060D08, 0x35FF78, false},
                {AsciiPreset::TrueColorCinema, L"Как в видео", L"TrueColor",   0xFF4D6D, 0x38BDF8, true},
                {AsciiPreset::CyberNeon,       L"Cyber Duo",   L"Cyber Duo",   0x090C16, 0x2DF0FF, false},
                {AsciiPreset::AmberCRT,        L"Amber CRT",   L"Amber CRT",   0x110B05, 0xFFB53D, false},
                {AsciiPreset::MinimalInk,      L"Paper Ink",   L"Paper Ink",   0xEAECE8, 0x1A1E21, false},
            };
            float pH = 27.0f * s;
            for (int i = 0; i < 6; ++i) {
                int col = i % 2;
                int row = i / 2;
                Gdiplus::RectF pr(irx + col * (pBtnW + 8.0f * s), iy + row * (pH + 5.0f * s), pBtnW, pH);
                int hi = addHit(pr, HitAction::PresetBtn, static_cast<int>(kPresets[i].id));
                bool sel = (cfg_.preset == kPresets[i].id);
                fillRoundRect(g, Gdiplus::SolidBrush(sel ? argb(46, 62, 232, 181) : (hoverIdx_ == hi ? argb(32, 255, 255, 255) : argb(18, 255, 255, 255))), pr, 8.0f * s);
                drawRoundRect(g, Gdiplus::Pen(sel ? cAccent : argb(28, 255, 255, 255), sel ? 1.5f : 1.0f), pr, 8.0f * s);
                if (kPresets[i].rgbTri) {
                    Gdiplus::SolidBrush dr(argb(255, 255, 77, 109)), dg(argb(255, 56, 232, 181)), db(argb(255, 56, 189, 248));
                    g.FillEllipse(&dr, pr.X + 7.0f * s, pr.Y + 8.5f * s, 9.5f * s, 9.5f * s);
                    g.FillEllipse(&dg, pr.X + 12.5f * s, pr.Y + 8.5f * s, 9.5f * s, 9.5f * s);
                    g.FillEllipse(&db, pr.X + 18.0f * s, pr.Y + 8.5f * s, 9.5f * s, 9.5f * s);
                } else {
                    Gdiplus::SolidBrush d1(rgbColor(kPresets[i].dot1));
                    Gdiplus::SolidBrush d2(rgbColor(kPresets[i].dot2));
                    g.FillEllipse(&d1, pr.X + 8.0f * s, pr.Y + 7.5f * s, 12.0f * s, 12.0f * s);
                    g.FillEllipse(&d2, pr.X + 15.0f * s, pr.Y + 7.5f * s, 12.0f * s, 12.0f * s);
                }
                Gdiplus::SolidBrush tb(sel ? cText : cMuted);
                g.DrawString(tr(kPresets[i].ru, kPresets[i].en).c_str(), -1, &fSmall,
                             Gdiplus::RectF(pr.X + 32.0f * s, pr.Y, pr.Width - 38.0f * s, pr.Height), &sfL, &tb);
            }
        }

        auto drawCycleChip = [&](const Gdiplus::RectF& r, const std::wstring& label, const std::wstring& val, HitAction act) {
            int hi = addHit(r, act);
            fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == hi ? argb(32, 255, 255, 255) : argb(18, 255, 255, 255)), r, 8.0f * s);
            drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), r, 8.0f * s);
            g.DrawString(label.c_str(), -1, &fSmall, Gdiplus::RectF(r.X + 9.0f * s, r.Y, r.Width * 0.42f, r.Height), &sfL, &brMuted);
            g.DrawString(val.c_str(), -1, &fSmall, Gdiplus::RectF(r.X + r.Width * 0.43f, r.Y, r.Width * 0.57f - 9.0f * s, r.Height), &sfR, &brAccent);
        };

        auto drawSliderRow = [&](float& sy, const std::wstring& label, const std::wstring& valStr, float val, float vmin, float vmax, HitAction act) {
            g.DrawString(label.c_str(), -1, &fSmall, Gdiplus::RectF(irx, sy, irw * 0.62f, 15.0f * s), &sfL, &brMuted);
            g.DrawString(valStr.c_str(), -1, &fSmall, Gdiplus::RectF(irx + irw * 0.52f, sy, irw * 0.48f, 15.0f * s), &sfR, &brText);
            sy += 16.0f * s;
            Gdiplus::RectF hitR(irx, sy, irw, 15.0f * s);
            addHit(hitR, act, 0, vmin, vmax);
            Gdiplus::RectF trk(irx, sy + 5.5f * s, irw, 4.0f * s);
            fillRoundRect(g, Gdiplus::SolidBrush(argb(36, 255, 255, 255)), trk, 2.0f * s);
            float t = std::clamp((val - vmin) / std::max(0.0001f, vmax - vmin), 0.0f, 1.0f);
            Gdiplus::RectF fl(irx, sy + 5.5f * s, std::max(4.0f * s, irw * t), 4.0f * s);
            Gdiplus::LinearGradientBrush slGrad(fl, cAccent, cCyan, 0.0f);
            fillRoundRect(g, slGrad, fl, 2.0f * s);
            Gdiplus::SolidBrush knobHalo(argb(72, 62, 232, 181));
            g.FillEllipse(&knobHalo, irx + irw * t - 7.5f * s, sy, 15.0f * s, 15.0f * s);
            g.FillEllipse(&brText, irx + irw * t - 5.0f * s, sy + 2.5f * s, 10.0f * s, 10.0f * s);
            sy += 20.0f * s;
        };

        int outW = 1920, outH = 1080;
        resolveOutputDims(cfg_, mediaInfo_, outW, outH);
        int gCols = 0, gRows = 0, gCw = 0, gCh = 0;
        af::render::computeGridDims(cfg_, outW, outH, gCols, gRows, gCw, gCh);

        // Group 2: Typography & Grid Density (100px)
        {
            float iy = drawSubCard(100.0f * s, L"СИМВОЛЫ И СЕТКА", L"TYPOGRAPHY & GRID");
            auto charsetLabel = [&]() -> std::wstring {
                switch (cfg_.charset) {
                    case CharsetPreset::ClassicDense: return L"Classic";
                    case CharsetPreset::Bourke70:     return L"Bourke 70";
                    case CharsetPreset::CleanShort:   return L"Minimal";
                    case CharsetPreset::BlockShades:  return L"░▒▓█";
                    case CharsetPreset::BinaryBits:   return L"01 Bits";
                    case CharsetPreset::Custom:       return L"Custom";
                }
                return L"Classic";
            };
            drawCycleChip(Gdiplus::RectF(irx, iy, pBtnW, 26.0f * s), tr(L"Набор", L"Chars"), charsetLabel(), HitAction::CharsetCycle);
            drawCycleChip(Gdiplus::RectF(irx + pBtnW + 8.0f * s, iy, pBtnW, 26.0f * s), tr(L"Шрифт", L"Font"), cfg_.fontName, HitAction::FontCycle);
            iy += 33.0f * s;
            wchar_t buf[64];
            swprintf_s(buf, L"%d px (%dx%d)", cfg_.cellHeight, gCols, gRows);
            drawSliderRow(iy, tr(L"Размер ячейки", L"Cell Size"), buf, static_cast<float>(cfg_.cellHeight), 8.0f, 28.0f, HitAction::SliderCellH);
        }

        // Group 3: Image & Edge Tuning (172px)
        {
            float iy = drawSubCard(172.0f * s, L"ТОН И КОНТУРЫ", L"IMAGE & EDGES");
            wchar_t buf[64];
            swprintf_s(buf, L"%+d%%", static_cast<int>(std::round(cfg_.brightness * 100.0f)));
            drawSliderRow(iy, tr(L"Яркость", L"Brightness"), buf, cfg_.brightness, -0.40f, 0.40f, HitAction::SliderBright);

            swprintf_s(buf, L"%.2fx", cfg_.contrast);
            drawSliderRow(iy, tr(L"Контраст", L"Contrast"), buf, cfg_.contrast, 0.50f, 2.40f, HitAction::SliderContrast);

            swprintf_s(buf, L"%.2f", cfg_.gamma);
            drawSliderRow(iy, tr(L"Гамма", L"Gamma"), buf, cfg_.gamma, 0.50f, 2.20f, HitAction::SliderGamma);

            swprintf_s(buf, L"%d%%", static_cast<int>(std::round(cfg_.edgeBoost * 100.0f)));
            drawSliderRow(iy, tr(L"Контуры (Edge)", L"Edge Boost"), buf, cfg_.edgeBoost, 0.0f, 1.0f, HitAction::SliderEdge);
        }

        // Group 4: Colors & Visual FX (124px)
        {
            float iy = drawSubCard(124.0f * s, L"ЦВЕТА И ЭФФЕКТЫ", L"COLORS & FX");
            auto colorModeStr = [&]() -> std::wstring {
                switch (cfg_.colorMode) {
                    case ColorMode::LumaShadedMono:  return tr(L"Моно", L"Mono");
                    case ColorMode::TrueColor:       return tr(L"Как видео", L"TrueColor");
                    case ColorMode::FullColorRich:   return tr(L"Цвет+Фон", L"Rich Color");
                    case ColorMode::GradientDuotone: return tr(L"Дуотон", L"Duotone");
                }
                return L"Mono";
            };
            float swW = 68.0f * s;
            float cmW = irw - swW * 2 - 12.0f * s;
            drawCycleChip(Gdiplus::RectF(irx, iy, cmW, 26.0f * s), tr(L"Режим", L"Mode"), colorModeStr(), HitAction::ColorModeCycle);

            auto drawSwatch = [&](float sx, const wchar_t* lbl, uint32_t rgbVal, HitAction act) {
                Gdiplus::RectF r(sx, iy, swW, 26.0f * s);
                int hi = addHit(r, act);
                fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == hi ? argb(36, 255, 255, 255) : argb(18, 255, 255, 255)), r, 8.0f * s);
                drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), r, 8.0f * s);
                Gdiplus::RectF crBox(sx + 6.0f * s, iy + 5.0f * s, 16.0f * s, 16.0f * s);
                fillRoundRect(g, Gdiplus::SolidBrush(rgbColor(rgbVal)), crBox, 4.0f * s);
                drawRoundRect(g, Gdiplus::Pen(argb(90, 255, 255, 255), 1.0f), crBox, 4.0f * s);
                g.DrawString(lbl, -1, &fSmall, Gdiplus::RectF(sx + 24.0f * s, iy, swW - 26.0f * s, 26.0f * s), &sfC, &brText);
            };
            drawSwatch(irx + cmW + 6.0f * s, L"BG", cfg_.bgRgb, HitAction::PickBgColor);
            drawSwatch(irx + cmW + swW + 12.0f * s, L"FG", cfg_.fgRgb, HitAction::PickFgColor);
            iy += 33.0f * s;

            struct TogItem { const wchar_t* ru; const wchar_t* en; bool on; HitAction act; };
            TogItem togs[] = {
                {L"Сканлайны", L"Scanlines", cfg_.scanlines, HitAction::ToggleScanlines},
                {L"Свечение",  L"Bloom",     cfg_.bloom,     HitAction::ToggleBloom},
                {L"Дизеринг",  L"Dither",    cfg_.orderedDither, HitAction::ToggleDither},
                {L"Инверсия",  L"Invert",    cfg_.invert,    HitAction::ToggleInvert},
                {L"Без полос", L"Fill 16:9", cfg_.fillFrame, HitAction::ToggleFill},
                {L"Звук",      L"Audio",     cfg_.keepAudio, HitAction::ToggleAudio},
            };
            float tw = (irw - 12.0f * s) / 3.0f;
            for (int i = 0; i < 6; ++i) {
                int col = i % 3;
                int row = i / 3;
                Gdiplus::RectF trR(irx + col * (tw + 6.0f * s), iy + row * 29.0f * s, tw, 24.0f * s);
                int hi = addHit(trR, togs[i].act);
                bool on = togs[i].on;
                fillRoundRect(g, Gdiplus::SolidBrush(on ? argb(44, 62, 232, 181) : (hoverIdx_ == hi ? argb(28, 255, 255, 255) : argb(14, 255, 255, 255))), trR, 7.0f * s);
                drawRoundRect(g, Gdiplus::Pen(on ? cAccent : argb(26, 255, 255, 255), 1.0f), trR, 7.0f * s);
                Gdiplus::SolidBrush tb(on ? cText : cMuted);
                g.DrawString(tr(togs[i].ru, togs[i].en).c_str(), -1, &fSmall, trR, &sfC, &tb);
            }
        }

        // Group 5: Output & Wallpaper Engine (2 rows -> 94px cleanly fitting at all heights!)
        {
            float remH = std::max(88.0f * s, (m.bodyTop + m.bodyH - 12.0f * s) - ry);
            float iy = drawSubCard(remH, L"ЭКСПОРТ И WALLPAPER ENGINE", L"EXPORT & WALLPAPER ENGINE");
            auto resStr = [&]() -> std::wstring {
                switch (cfg_.resolution) {
                    case OutputResolution::FHD1080: return L"1920x1080";
                    case OutputResolution::QHD1440: return L"2560x1440";
                    case OutputResolution::UHD4K:   return L"3840x2160";
                    case OutputResolution::MatchSource: return tr(L"Исходн.", L"Source");
                }
                return L"1080p";
            };
            std::wstring fpsStr = (cfg_.targetFps > 0) ? (std::to_wstring(cfg_.targetFps) + L" FPS") : tr(L"Исходн.", L"Source");
            std::wstring crfStr = (cfg_.crf <= 14) ? tr(L"Ультра (14)", L"Ultra (14)")
                                : (cfg_.crf <= 16 ? tr(L"Высокое (16)", L"High (16)") : tr(L"Среднее (20)", L"Bal (20)"));
            drawCycleChip(Gdiplus::RectF(irx, iy, pBtnW, 26.0f * s), tr(L"Формат", L"Res"), resStr(), HitAction::CycleResolution);
            drawCycleChip(Gdiplus::RectF(irx + pBtnW + 8.0f * s, iy, pBtnW, 26.0f * s), L"FPS", fpsStr, HitAction::CycleFps);
            iy += 32.0f * s;
            drawCycleChip(Gdiplus::RectF(irx, iy, pBtnW, 26.0f * s), tr(L"Качество", L"Qual"), crfStr, HitAction::CycleCrf);

            Gdiplus::RectF monBtn(irx + pBtnW + 8.0f * s, iy, pBtnW, 26.0f * s);
            int monHi = addHit(monBtn, HitAction::ToggleAllMonitors);
            fillRoundRect(g, Gdiplus::SolidBrush(allMonitors_ ? argb(42, 56, 189, 248) : (hoverIdx_ == monHi ? argb(28, 255, 255, 255) : argb(14, 255, 255, 255))), monBtn, 8.0f * s);
            drawRoundRect(g, Gdiplus::Pen(allMonitors_ ? cCyan : argb(26, 255, 255, 255), 1.0f), monBtn, 8.0f * s);
            Gdiplus::SolidBrush mb(allMonitors_ ? cText : cMuted);
            g.DrawString(allMonitors_ ? tr(L"Мониторы: Все", L"Monitors: All").c_str() : tr(L"Мониторы: 1-й", L"Monitor: Main").c_str(),
                         -1, &fSmall, monBtn, &sfC, &mb);
        }
    }

    BitBlt(hdc, 0, 0, w, h, backDc_, 0, 0, SRCCOPY);
    if (!dumpUiPath_.empty() && ++dumpTick_ == 2) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 24;
        bmi.bmiHeader.biCompression = BI_RGB;
        int stride = ((w * 3 + 3) & ~3);
        std::vector<uint8_t> bits(static_cast<size_t>(stride) * h);
        if (GetDIBits(backDc_, backBmp_, 0, h, bits.data(), &bmi, DIB_RGB_COLORS)) {
            BITMAPFILEHEADER bfh{};
            bfh.bfType = 0x4D42;
            bfh.bfOffBits = sizeof(bfh) + sizeof(BITMAPINFOHEADER);
            bfh.bfSize = bfh.bfOffBits + static_cast<DWORD>(bits.size());
            HANDLE hf = CreateFileW(dumpUiPath_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hf != INVALID_HANDLE_VALUE) {
                DWORD wr = 0;
                WriteFile(hf, &bfh, sizeof(bfh), &wr, nullptr);
                WriteFile(hf, &bmi.bmiHeader, sizeof(BITMAPINFOHEADER), &wr, nullptr);
                WriteFile(hf, bits.data(), static_cast<DWORD>(bits.size()), &wr, nullptr);
                CloseHandle(hf);
            }
        }
        dumpUiPath_.clear();
    }
}

void StudioWindow::applySliderFromX(const HitZone& hz, int clientX) {
    float t = (static_cast<float>(clientX) - hz.rect.X) / std::max(1.0f, hz.rect.Width);
    t = std::clamp(t, 0.0f, 1.0f);
    float val = hz.valMin + t * (hz.valMax - hz.valMin);

    switch (hz.action) {
        case HitAction::SplitDivider:
            splitRatio_ = t;
            break;
        case HitAction::ScrubBar:
            if (!previewFrames_.empty()) {
                playingPreview_ = false;
                previewIdx_ = static_cast<size_t>(std::round(t * (previewFrames_.size() - 1)));
                invalidatePreview();
            }
            break;
        case HitAction::SliderCellH: {
            int nh = std::clamp(static_cast<int>(std::round(val)), 8, 28);
            if (nh != cfg_.cellHeight) { cfg_.cellHeight = nh; invalidateAtlas(); }
            break;
        }
        case HitAction::SliderBright:
            cfg_.brightness = std::round(val * 100.0f) / 100.0f;
            invalidatePreview();
            break;
        case HitAction::SliderContrast:
            cfg_.contrast = std::round(val * 100.0f) / 100.0f;
            invalidatePreview();
            break;
        case HitAction::SliderGamma:
            cfg_.gamma = std::round(val * 100.0f) / 100.0f;
            invalidatePreview();
            break;
        case HitAction::SliderEdge:
            cfg_.edgeBoost = std::round(val * 100.0f) / 100.0f;
            invalidatePreview();
            break;
        default: break;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void StudioWindow::pickColor(uint32_t& targetRgb) {
    static COLORREF cust[16]{};
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = hwnd_;
    cc.lpCustColors = cust;
    cc.rgbResult = RGB((targetRgb >> 16) & 0xFF, (targetRgb >> 8) & 0xFF, targetRgb & 0xFF);
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) {
        targetRgb = (static_cast<uint32_t>(GetRValue(cc.rgbResult)) << 16) |
                    (static_cast<uint32_t>(GetGValue(cc.rgbResult)) << 8) |
                    static_cast<uint32_t>(GetBValue(cc.rgbResult));
        invalidatePreview();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void StudioWindow::openVideoDialog() {
    wchar_t fileBuf[1024]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Video & GIF (*.mp4;*.mkv;*.mov;*.webm;*.avi;*.gif;*.wmv;*.m4v)\0*.mp4;*.mkv;*.mov;*.webm;*.avi;*.gif;*.wmv;*.m4v\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = 1024;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        loadVideoFile(fileBuf);
    }
}

void StudioWindow::loadVideoFile(const std::wstring& path) {
    if (path.empty() || rendering_.load()) return;
    if (!ff_.valid) {
        std::lock_guard<std::mutex> lk(mu_);
        statusBanner_ = tr(L"FFmpeg не найден! Нажмите «Установить FFmpeg» вверху справа.",
                           L"FFmpeg not found! Click Install FFmpeg at top-right.");
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    videoPath_ = path;
    wallpaperTitle_ = defaultTitleFromPath(path);
    if (titleEdit_) SetWindowTextW(titleEdit_, wallpaperTitle_.c_str());

    if (loadThread_.joinable()) loadThread_.join();
    loadingMedia_.store(true);
    {
        std::lock_guard<std::mutex> lk(mu_);
        statusBanner_ = tr(L"Загрузка видео и извлечение кадров превью...", L"Loading video & extracting preview frames...");
        renderOk_ = false;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);

    bool fillNow = cfg_.fillFrame;
    loadThread_ = std::thread([this, path, fillNow]() {
        MediaInfo mi = af::media::probeMedia(ff_, path);
        std::vector<std::vector<uint8_t>> frames;
        if (mi.valid) {
            int count = mi.durationSec > 1.2 ? 16 : 6;
            af::media::extractPreviewStrip(ff_, path, mi.durationSec, kPrevW, kPrevH, fillNow, count, frames, &shuttingDown_);
        }
        if (shuttingDown_.load()) return;
        {
            std::lock_guard<std::mutex> lk(mu_);
            mediaInfo_ = mi;
            if (!frames.empty()) {
                isProceduralDemo_ = false;
                previewFrames_ = std::move(frames);
                previewDownsampledDirty_ = true;
                previewIdx_ = 0;
                playingPreview_ = previewFrames_.size() > 1;
                statusBanner_ = tr(L"Видео готово к генерации! Настройте стиль и нажмите кнопку ниже.",
                                   L"Video ready! Tweak style & click Generate below.");
            } else {
                statusBanner_ = tr(L"Не удалось декодировать видео — проверьте файл.",
                                   L"Could not decode video file.");
            }
        }
        loadingMedia_.store(false);
        if (hwnd_) PostMessageW(hwnd_, WM_APP_MEDIA_READY, 0, 0);
    });
}

void StudioWindow::startRender(bool installToWe) {
    if (rendering_.load()) {
        cancelRender();
        return;
    }
    if (!ff_.valid) {
        std::lock_guard<std::mutex> lk(mu_);
        statusBanner_ = tr(L"Нужен FFmpeg! Нажмите «Установить FFmpeg» или положите ffmpeg.exe рядом.",
                           L"FFmpeg required! Click Install FFmpeg or place ffmpeg.exe beside AsciiForge.exe.");
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (videoPath_.empty() || !mediaInfo_.valid) {
        openVideoDialog();
        if (videoPath_.empty() || !mediaInfo_.valid) return;
    }

    wallpaperTitle_ = sanitizeAndPickTitle(titleEdit_);
    std::wstring targetParent;
    if (installToWe && we_.found) {
        targetParent = we_.projectsDir;
    } else {
        BROWSEINFOW bi{};
        bi.hwndOwner = hwnd_;
        std::wstring prompt = tr(L"Выберите папку для сохранения ASCII обоев", L"Select folder to save ASCII Wallpaper");
        bi.lpszTitle = prompt.c_str();
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
        if (!pidl) return;
        wchar_t dirBuf[MAX_PATH]{};
        bool gotPath = SHGetPathFromIDListW(pidl, dirBuf) != FALSE;
        CoTaskMemFree(pidl);
        if (!gotPath) return;
        targetParent = dirBuf;
    }

    // Stage ALL rendering OUTSIDE Wallpaper Engine's watched directory until 100% finished & valid!
    std::wstring stageDir = af::we::createTempStageDir();
    std::wstring stageMp4 = (fs::path(stageDir) / L"wallpaper.mp4").wstring();
    std::wstring stageJpg = (fs::path(stageDir) / L"preview.jpg").wstring();
    std::wstring srcName = fs::path(videoPath_).filename().wstring();

    if (renderThread_.joinable()) renderThread_.join();
    cancelRender_.store(false);
    rendering_.store(true);
    {
        std::lock_guard<std::mutex> lk(mu_);
        renderOk_ = false;
        renderProg_ = RenderProgress{};
        statusBanner_ = tr(L"Подготовка рендера...", L"Preparing render...");
    }
    InvalidateRect(hwnd_, nullptr, FALSE);

    AsciiConfig cfgSnap = cfg_;
    MediaInfo miSnap = mediaInfo_;
    std::wstring inPath = videoPath_;
    std::wstring titleSnap = wallpaperTitle_;
    WeInfo weSnap = we_;
    bool allMon = allMonitors_;

    renderThread_ = std::thread([this, cfgSnap, miSnap, inPath, stageDir, stageMp4, stageJpg,
                                 targetParent, srcName, titleSnap, weSnap, installToWe, allMon]() {
        std::string err;
        auto lastPost = std::chrono::steady_clock::now();
        bool ok = af::render::renderVideoToMp4(
            ff_, inPath, miSnap, cfgSnap, stageMp4, stageJpg, cancelRender_,
            [this, &lastPost](const RenderProgress& rp) {
                auto now = std::chrono::steady_clock::now();
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    renderProg_ = rp;
                }
                if (now - lastPost >= std::chrono::milliseconds(90)) {
                    lastPost = now;
                    if (hwnd_) PostMessageW(hwnd_, WM_APP_RENDER_PROGRESS, 0, 0);
                }
            },
            &err);

        std::wstring finalProjDir;
        std::wstring finalMp4;
        af::we::ApplyOutcome applyRes = af::we::ApplyOutcome::Failed;
        if (ok) {
            MediaInfo checkOut = af::media::probeMedia(ff_, stageMp4);
            if (!checkOut.valid) {
                ok = false;
                err = "Rendered MP4 failed integrity validation";
            } else if (!af::we::commitProjectAtomically(stageDir, targetParent, titleSnap, srcName, finalProjDir, finalMp4)) {
                ok = false;
                err = "Failed to copy finished project into target folder";
            } else if (installToWe && weSnap.found) {
                std::wstring projJson = (fs::path(finalProjDir) / L"project.json").wstring();
                applyRes = af::we::applyWallpaper(weSnap, projJson, allMon);
            }
        }

        if (!ok) {
            af::we::removeDirQuietly(stageDir);
        }

        if (shuttingDown_.load()) return;
        {
            std::lock_guard<std::mutex> lk(mu_);
            renderOk_ = ok;
            if (ok) {
                lastOutputMp4_ = finalMp4;
                lastProjectDir_ = finalProjDir;
                if (installToWe && weSnap.found) {
                    if (applyRes == af::we::ApplyOutcome::Applied) {
                        statusBanner_ = tr(L"✓ Готово! Обои сохранены и применены в Wallpaper Engine!",
                                           L"✓ Done! Wallpaper saved & applied in Wallpaper Engine!");
                    } else if (applyRes == af::we::ApplyOutcome::SafeStartBlocking) {
                        statusBanner_ = tr(L"✓ Сохранено в WE! Подтвердите окно Safe Start в WE и нажмите «▶ В WE»",
                                           L"✓ Saved! Dismiss Safe Start in Wallpaper Engine, then click Apply");
                    } else {
                        statusBanner_ = tr(L"✓ Сохранено в библиотеку WE (откройте «Установленные» в Wallpaper Engine)",
                                           L"✓ Saved to WE library (select it in Wallpaper Engine Installed tab)");
                    }
                } else {
                    statusBanner_ = tr(L"✓ Готово! Обои и проект сохранены в выбранную папку.",
                                       L"✓ Done! Wallpaper & WE project saved to folder.");
                }
            } else if (cancelRender_.load()) {
                statusBanner_ = tr(L"Рендер отменён.", L"Render cancelled.");
            } else {
                statusBanner_ = tr(L"Ошибка рендера: ", L"Render error: ") + toWide(err);
            }
        }
        rendering_.store(false);
        if (hwnd_) PostMessageW(hwnd_, WM_APP_RENDER_DONE, ok ? 1 : 0, 0);
    });
}

void StudioWindow::cancelRender() {
    cancelRender_.store(true);
}

void StudioWindow::browseWeFolder() {
    BROWSEINFOW bi{};
    bi.hwndOwner = hwnd_;
    std::wstring prompt = tr(L"Укажите папку Wallpaper Engine (где wallpaper64.exe)", L"Select Wallpaper Engine directory (containing wallpaper64.exe)");
    bi.lpszTitle = prompt.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return;
    wchar_t buf[MAX_PATH]{};
    if (SHGetPathFromIDListW(pidl, buf)) {
        WeInfo cand = af::we::detectWallpaperEngine(buf);
        if (cand.found) {
            we_ = cand;
            statusBanner_ = tr(L"Wallpaper Engine подключён ✓", L"Wallpaper Engine connected ✓");
        } else {
            statusBanner_ = tr(L"В выбранной папке не найден wallpaper64.exe", L"wallpaper64.exe not found in selected folder");
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    CoTaskMemFree(pidl);
}

void StudioWindow::installFfmpegWinget() {
    if (ff_.valid) return;
    std::lock_guard<std::mutex> lk(mu_);
    statusBanner_ = tr(L"Запускаю установку FFmpeg через winget...", L"Installing FFmpeg via winget...");
    std::thread([this]() {
        ShellExecuteW(nullptr, L"open", L"cmd.exe",
                      L"/c winget install --id Gyan.FFmpeg -e --accept-source-agreements --accept-package-agreements",
                      nullptr, SW_SHOW);
        for (int i = 0; i < 40 && !shuttingDown_.load(); ++i) {
            Sleep(1500);
            auto fp = af::media::findFfmpeg();
            if (fp.valid) {
                ff_ = fp;
                if (hwnd_) PostMessageW(hwnd_, WM_APP_ENV_REFRESH, 0, 0);
                break;
            }
        }
    }).detach();
}

void StudioWindow::openOutputFolder() {
    if (!lastProjectDir_.empty()) {
        ShellExecuteW(nullptr, L"open", lastProjectDir_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void StudioWindow::reapplyLastToWe() {
    if (lastProjectDir_.empty() || !we_.found || rendering_.load()) return;
    std::wstring projJson = (fs::path(lastProjectDir_) / L"project.json").wstring();
    WeInfo weSnap = we_;
    bool allMon = allMonitors_;
    {
        std::lock_guard<std::mutex> lk(mu_);
        statusBanner_ = tr(L"Применяю обои в Wallpaper Engine...", L"Applying wallpaper to Wallpaper Engine...");
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
    std::thread([this, weSnap, projJson, allMon]() {
        auto res = af::we::applyWallpaper(weSnap, projJson, allMon);
        if (shuttingDown_.load()) return;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (res == af::we::ApplyOutcome::Applied) {
                statusBanner_ = tr(L"✓ Обои применены в Wallpaper Engine!", L"✓ Applied in Wallpaper Engine!");
            } else if (res == af::we::ApplyOutcome::SafeStartBlocking) {
                statusBanner_ = tr(L"Закройте окно Safe Start / Error в WE, затем нажмите «▶ В WE»",
                                   L"Dismiss Safe Start / Error in WE first, then click Apply");
            } else {
                statusBanner_ = tr(L"Выберите обои в окне Wallpaper Engine -> Установленные",
                                   L"Select the wallpaper inside Wallpaper Engine -> Installed");
            }
        }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_ENV_REFRESH, 0, 0);
    }).detach();
}

LRESULT CALLBACK StudioWindow::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    StudioWindow* self = reinterpret_cast<StudioWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<StudioWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    }
    if (self) return self->handleMsg(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT StudioWindow::handleMsg(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, RGB(240, 245, 250));
            SetBkColor(hdc, RGB(16, 23, 34));
            return reinterpret_cast<LRESULT>(titleBgBrush_);
        }

        case WM_SIZE:
            updateTitleEditRect();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = static_cast<LONG>(1060 * dpiScale_);
            mmi->ptMinTrackSize.y = static_cast<LONG>(700 * dpiScale_);
            return 0;
        }

        case WM_TIMER:
            if (wp == TIMER_ANIM) {
                // Pause preview playback while rendering or actively dragging sliders so zero lag!
                if (playingPreview_ && !rendering_.load() && activeDrag_ == HitAction::None) {
                    size_t n = 0;
                    {
                        std::lock_guard<std::mutex> lk(mu_);
                        n = previewFrames_.size();
                        if (n > 1) {
                            previewIdx_ = (previewIdx_ + 1) % n;
                            invalidatePreview();
                        }
                    }
                    if (n > 1) InvalidateRect(hwnd_, nullptr, FALSE);
                }
            }
            return 0;

        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wp);
            wchar_t fbuf[1024]{};
            if (DragQueryFileW(drop, 0, fbuf, 1024) > 0) {
                loadVideoFile(fbuf);
            }
            DragFinish(drop);
            return 0;
        }

        case WM_APP_MEDIA_READY:
            invalidatePreview();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;

        case WM_APP_RENDER_PROGRESS:
        case WM_APP_RENDER_DONE:
        case WM_APP_ENV_REFRESH:
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd_, &ps);
            paint(hdc);
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            RECT wr{};
            GetWindowRect(hwnd_, &wr);
            int border = static_cast<int>(6 * dpiScale_);
            bool left = pt.x < wr.left + border;
            bool right = pt.x >= wr.right - border;
            bool top = pt.y < wr.top + border;
            bool bot = pt.y >= wr.bottom - border;
            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bot && left) return HTBOTTOMLEFT;
            if (bot && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bot) return HTBOTTOM;
            return HTCLIENT;
        }

        case WM_MOUSEMOVE: {
            int x = GET_X_LPARAM(lp);
            int y = GET_Y_LPARAM(lp);
            if (activeDrag_ != HitAction::None) {
                applySliderFromX(dragZone_, x);
                return 0;
            }
            int found = -1;
            for (int i = static_cast<int>(hits_.size()) - 1; i >= 0; --i) {
                if (hits_[i].rect.Contains(static_cast<float>(x), static_cast<float>(y))) {
                    found = i;
                    break;
                }
            }
            if (found != hoverIdx_) {
                hoverIdx_ = found;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (hoverIdx_ != -1) {
                hoverIdx_ = -1;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONDBLCLK: {
            int x = GET_X_LPARAM(lp);
            int y = GET_Y_LPARAM(lp);
            if (viewportRect_.Contains(static_cast<float>(x), static_cast<float>(y))) {
                splitRatio_ = (splitRatio_ > 0.1f && splitRatio_ < 0.9f) ? 0.0f : (splitRatio_ <= 0.1f ? 0.5f : 0.32f);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (y < static_cast<int>(54 * dpiScale_)) {
                ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
                return 0;
            }
            break;
        }

        case WM_LBUTTONDOWN: {
            int x = GET_X_LPARAM(lp);
            int y = GET_Y_LPARAM(lp);
            SetFocus(hwnd_);

            for (int i = static_cast<int>(hits_.size()) - 1; i >= 0; --i) {
                const auto& hz = hits_[i];
                if (!hz.rect.Contains(static_cast<float>(x), static_cast<float>(y))) continue;

                switch (hz.action) {
                    case HitAction::SplitDivider:
                    case HitAction::ScrubBar:
                    case HitAction::SliderCellH:
                    case HitAction::SliderBright:
                    case HitAction::SliderContrast:
                    case HitAction::SliderGamma:
                    case HitAction::SliderEdge:
                        activeDrag_ = hz.action;
                        dragZone_ = hz;
                        SetCapture(hwnd_);
                        applySliderFromX(hz, x);
                        return 0;

                    case HitAction::TitleMinimize: ShowWindow(hwnd_, SW_MINIMIZE); return 0;
                    case HitAction::TitleMaximize: ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE); return 0;
                    case HitAction::TitleClose:    PostMessageW(hwnd_, WM_CLOSE, 0, 0); return 0;
                    case HitAction::ToggleLang:
                        langRu_ = !langRu_;
                        updateTitleEditRect();
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        return 0;
                    case HitAction::InstallFfmpeg: installFfmpegWinget(); return 0;
                    case HitAction::BrowseWeDir:   browseWeFolder(); return 0;
                    case HitAction::OpenVideo:     openVideoDialog(); return 0;
                    case HitAction::DemoPreview:   videoPath_.clear(); mediaInfo_ = MediaInfo{}; loadProceduralDemo(); return 0;
                    case HitAction::PlayPause:     playingPreview_ = !playingPreview_; InvalidateRect(hwnd_, nullptr, FALSE); return 0;

                    case HitAction::PresetBtn:
                        applyPreset(cfg_, static_cast<AsciiPreset>(hz.param));
                        invalidateAtlas();
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        return 0;

                    case HitAction::CharsetCycle: {
                        int nxt = (static_cast<int>(cfg_.charset) + 1) % 5;
                        cfg_.charset = static_cast<CharsetPreset>(nxt);
                        invalidateAtlas();
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        return 0;
                    }
                    case HitAction::FontCycle: {
                        static const wchar_t* kFonts[] = {L"Consolas", L"Cascadia Mono", L"Lucida Console", L"Courier New"};
                        int cur = 0;
                        for (int f = 0; f < 4; ++f) if (cfg_.fontName == kFonts[f]) cur = f;
                        cfg_.fontName = kFonts[(cur + 1) % 4];
                        invalidateAtlas();
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        return 0;
                    }
                    case HitAction::ColorModeCycle: {
                        int nxt = (static_cast<int>(cfg_.colorMode) + 1) % 4;
                        cfg_.colorMode = static_cast<ColorMode>(nxt);
                        invalidatePreview();
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        return 0;
                    }
                    case HitAction::PickBgColor: pickColor(cfg_.bgRgb); return 0;
                    case HitAction::PickFgColor: pickColor(cfg_.fgRgb); return 0;

                    case HitAction::ToggleScanlines: cfg_.scanlines = !cfg_.scanlines; invalidatePreview(); InvalidateRect(hwnd_, nullptr, FALSE); return 0;
                    case HitAction::ToggleBloom:     cfg_.bloom = !cfg_.bloom; invalidatePreview(); InvalidateRect(hwnd_, nullptr, FALSE); return 0;
                    case HitAction::ToggleDither:    cfg_.orderedDither = !cfg_.orderedDither; invalidatePreview(); InvalidateRect(hwnd_, nullptr, FALSE); return 0;
                    case HitAction::ToggleInvert:    cfg_.invert = !cfg_.invert; invalidatePreview(); InvalidateRect(hwnd_, nullptr, FALSE); return 0;
                    case HitAction::ToggleFill:
                        cfg_.fillFrame = !cfg_.fillFrame;
                        if (!videoPath_.empty()) loadVideoFile(videoPath_);
                        else InvalidateRect(hwnd_, nullptr, FALSE);
                        return 0;
                    case HitAction::ToggleAudio:       cfg_.keepAudio = !cfg_.keepAudio; InvalidateRect(hwnd_, nullptr, FALSE); return 0;
                    case HitAction::ToggleAllMonitors: allMonitors_ = !allMonitors_; InvalidateRect(hwnd_, nullptr, FALSE); return 0;

                    case HitAction::CycleResolution: {
                        int nxt = (static_cast<int>(cfg_.resolution) + 1) % 4;
                        cfg_.resolution = static_cast<OutputResolution>(nxt);
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        return 0;
                    }
                    case HitAction::CycleFps: {
                        static constexpr int kFps[] = {30, 60, 24, 0};
                        int cur = 0;
                        for (int f = 0; f < 4; ++f) if (cfg_.targetFps == kFps[f]) cur = f;
                        cfg_.targetFps = kFps[(cur + 1) % 4];
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        return 0;
                    }
                    case HitAction::CycleCrf: {
                        static constexpr int kCrfs[] = {16, 14, 20};
                        int cur = 0;
                        for (int c = 0; c < 3; ++c) if (cfg_.crf == kCrfs[c]) cur = c;
                        cfg_.crf = kCrfs[(cur + 1) % 3];
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        return 0;
                    }

                    case HitAction::ApplyToWe:        startRender(true); return 0;
                    case HitAction::ExportMp4:        startRender(false); return 0;
                    case HitAction::OpenOutputFolder: openOutputFolder(); return 0;
                    case HitAction::ReapplyWe:        reapplyLastToWe(); return 0;
                    default: break;
                }
            }

            if (y < static_cast<int>(54 * dpiScale_)) {
                ReleaseCapture();
                SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                return 0;
            }
            return 0;
        }

        case WM_LBUTTONUP:
            if (activeDrag_ != HitAction::None) {
                activeDrag_ = HitAction::None;
                ReleaseCapture();
            }
            return 0;

        case WM_CLOSE:
            DestroyWindow(hwnd_);
            return 0;

        case WM_DESTROY:
            shutdown();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace af::ui
