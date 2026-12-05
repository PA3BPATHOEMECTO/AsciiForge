#include "ui/studio_window.hpp"
#include "resource.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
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
        int y1 = std::max(y0 + 1, ((y + 1) * sh) / dh);
        y1 = std::min(sh, y1);
        for (int x = 0; x < dw; ++x) {
            int x0 = (x * sw) / dw;
            int x1 = std::max(x0 + 1, ((x + 1) * sw) / dw);
            x1 = std::min(sw, x1);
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

bool StudioWindow::create(HINSTANCE hInst, bool smokeTest) {
    hInst_ = hInst;
    smokeTest_ = smokeTest;
    langRu_ = isRussianSystemUi();
    applyPreset(cfg_, AsciiPreset::SilverTerminal);

    ff_ = af::media::findFfmpeg();
    we_ = af::we::detectWallpaperEngine();
    statusBanner_ = we_.found
        ? tr(L"Готов к работе • Перетащите видео или нажмите «Выбрать видео»",
             L"Ready • Drag & drop a video or click Open Video")
        : tr(L"Готов • Укажите путь к Wallpaper Engine или экспортируйте в MP4",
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
    int winH = static_cast<int>(800 * dpiScale_);
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    winW = std::min(winW, static_cast<int>(wa.right - wa.left - 32));
    winH = std::min(winH, static_cast<int>(wa.bottom - wa.top - 32));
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

    // Enable Windows 11 DWM rounded corners & dark backdrop preference
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd_, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    DWORD corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd_, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));

    // Native dark-styled EDIT box for Wallpaper Title
    titleBgBrush_ = CreateSolidBrush(RGB(18, 24, 34));
    titleFont_ = CreateFontW(static_cast<int>(-13 * dpiScale_), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    titleEdit_ = CreateWindowExW(
        0, L"EDIT", wallpaperTitle_.c_str(),
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 200, 24, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TITLE_EDIT)), hInst, nullptr);
    SendMessageW(titleEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont_), TRUE);
    updateTitleEditRect();

    loadProceduralDemo();
    SetTimer(hwnd_, TIMER_ANIM, 33, nullptr);
    return true;
}

void StudioWindow::show() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
}

void StudioWindow::shutdown() {
    shuttingDown_.store(true);
    cancelRender_.store(true);
    if (hwnd_) KillTimer(hwnd_, TIMER_ANIM);
    if (loadThread_.joinable()) loadThread_.join();
    if (renderThread_.joinable()) renderThread_.join();
    origBmp_.reset();
    asciiBmp_.reset();
    bgQuarterBmp_.reset();
    if (titleFont_) { DeleteObject(titleFont_); titleFont_ = nullptr; }
    if (titleBgBrush_) { DeleteObject(titleBgBrush_); titleBgBrush_ = nullptr; }
}

void StudioWindow::loadProceduralDemo() {
    // Generate 16 lush high-contrast demo frames (neon glowing torus/wave/horizon grid)
    std::lock_guard<std::mutex> lk(mu_);
    isProceduralDemo_ = true;
    previewFrames_.clear();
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
    invalidatePreview();
}

void StudioWindow::updateTitleEditRect() {
    if (!hwnd_ || !titleEdit_) return;
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    float s = dpiScale_;
    float rightW = 396.0f * s;
    float leftW = (cr.right - cr.left) - rightW - 24.0f * s;
    float x = 22.0f * s + 136.0f * s;
    float w = std::max(140.0f * s, leftW - 280.0f * s);
    float y = 74.0f * s;
    float h = 24.0f * s;
    MoveWindow(titleEdit_, static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h), TRUE);
}

void StudioWindow::ensurePreviewRendered() {
    if (previewFrames_.empty()) return;
    if (atlasDirty_) {
        AsciiConfig prevCfg = cfg_;
        // Scale preview cell size proportionally so preview density matches selected final output!
        int outW = 1920, outH = 1080;
        resolveOutputDims(cfg_, mediaInfo_, outW, outH);
        float ratio = static_cast<float>(kPrevW) / static_cast<float>(std::max(640, outW));
        prevCfg.cellHeight = std::max(7, static_cast<int>(std::round(cfg_.cellHeight * ratio * 1.45f)));
        previewAtlas_ = af::render::buildGlyphAtlas(prevCfg);
        atlasDirty_ = false;
        previewDirty_ = true;
    }

    if (!previewDirty_) return;

    std::vector<uint8_t> srcFrame;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (previewFrames_.empty()) return;
        size_t idx = std::min(previewIdx_, previewFrames_.size() - 1);
        srcFrame = previewFrames_[idx];
    }

    int cols = std::max(16, kPrevW / std::max(4, previewAtlas_.cellW));
    int rows = std::max(12, kPrevH / std::max(6, previewAtlas_.cellH));

    previewCellRgb_.resize(static_cast<size_t>(cols) * rows * 3);
    downsampleAreaRgb(srcFrame.data(), kPrevW, kPrevH, previewCellRgb_.data(), cols, rows);

    previewAsciiRgb_.resize(static_cast<size_t>(kPrevW) * kPrevH * 3);
    af::render::renderAsciiFrameRgb24(previewAtlas_, cfg_, previewCellRgb_.data(), cols, rows, previewAsciiRgb_.data(), kPrevW, kPrevH);

    previewOrigBgra_.resize(static_cast<size_t>(kPrevW) * kPrevH * 4);
    previewAsciiBgra_.resize(static_cast<size_t>(kPrevW) * kPrevH * 4);
    af::render::rgb24ToBgra32(srcFrame.data(), previewOrigBgra_.data(), kPrevW, kPrevH);
    af::render::rgb24ToBgra32(previewAsciiRgb_.data(), previewAsciiBgra_.data(), kPrevW, kPrevH);

    origBmp_ = std::make_unique<Gdiplus::Bitmap>(kPrevW, kPrevH, kPrevW * 4, PixelFormat32bppARGB, previewOrigBgra_.data());
    asciiBmp_ = std::make_unique<Gdiplus::Bitmap>(kPrevW, kPrevH, kPrevW * 4, PixelFormat32bppARGB, previewAsciiBgra_.data());
    previewDirty_ = false;
}

void StudioWindow::rebuildAmbientCache(int w, int h) {
    int qw = std::max(64, w / 4);
    int qh = std::max(64, h / 4);
    if (qw != bgQWidth_ || qh != bgQHeight_) {
        bgQWidth_ = qw;
        bgQHeight_ = qh;
        bgPixels_.assign(static_cast<size_t>(qw) * qh, 0);
        bgQuarterBmp_ = std::make_unique<Gdiplus::Bitmap>(qw, qh, qw * 4, PixelFormat32bppARGB,
                                                          reinterpret_cast<BYTE*>(bgPixels_.data()));
        bgLastPhase_ = -1.0f;
    }
    if (std::fabs(bgPhase_ - bgLastPhase_) < 0.015f) return;
    bgLastPhase_ = bgPhase_;

    for (int y = 0; y < qh; ++y) {
        float ny = static_cast<float>(y) / qh;
        for (int x = 0; x < qw; ++x) {
            float nx = static_cast<float>(x) / qw;
            float w1 = 0.5f + 0.5f * std::sin(nx * 3.1f + bgPhase_ * 0.9f + std::cos(ny * 2.4f - bgPhase_ * 0.6f));
            float w2 = 0.5f + 0.5f * std::cos(ny * 2.8f - nx * 2.1f + bgPhase_ * 0.7f);
            float e1 = std::exp(-((nx - 0.18f - 0.08f * std::sin(bgPhase_)) * (nx - 0.18f - 0.08f * std::sin(bgPhase_)) +
                                  (ny - 0.22f) * (ny - 0.22f)) * 5.2f);
            float e2 = std::exp(-((nx - 0.84f) * (nx - 0.84f) +
                                  (ny - 0.78f + 0.08f * std::cos(bgPhase_ * 0.8f)) * (ny - 0.78f + 0.08f * std::cos(bgPhase_ * 0.8f))) * 4.6f);

            int r = static_cast<int>(10 + 10 * w1 + 24 * e2);
            int g = static_cast<int>(13 + 18 * w1 + 42 * e1 + 14 * w2);
            int b = static_cast<int>(19 + 24 * w2 + 34 * e1 + 48 * e2);
            bgPixels_[static_cast<size_t>(y) * qw + x] =
                (0xFFu << 24) | (std::clamp(r, 0, 255) << 16) | (std::clamp(g, 0, 255) << 8) | std::clamp(b, 0, 255);
        }
    }
}

void StudioWindow::paintBackground(Gdiplus::Graphics& g, int w, int h) {
    rebuildAmbientCache(w, h);
    if (bgQuarterBmp_) {
        g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
        g.DrawImage(bgQuarterBmp_.get(), Gdiplus::Rect(0, 0, w, h), 0, 0, bgQWidth_, bgQHeight_, Gdiplus::UnitPixel);
    } else {
        g.Clear(argb(255, 10, 14, 20));
    }

    // Ultra-subtle ambient floating ASCII sparks along top & right periphery
    Gdiplus::Font fTiny(L"Consolas", 11.0f * dpiScale_, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    const wchar_t* glyphs = L"#*+:=.~>@";
    for (int i = 0; i < 14; ++i) {
        float px = std::fmod(static_cast<float>(i * 197 + 40), static_cast<float>(w));
        float py = std::fmod(static_cast<float>(i * 131 + bgPhase_ * 22.0f), static_cast<float>(h));
        uint8_t al = static_cast<uint8_t>(10 + 8 * std::sin(bgPhase_ * 1.4f + i));
        Gdiplus::SolidBrush sb(argb(al, 80, 238, 192));
        wchar_t ch[2]{glyphs[i % 9], 0};
        g.DrawString(ch, 1, &fTiny, Gdiplus::PointF(px, py), &sb);
    }
}

void StudioWindow::paint(HDC hdc) {
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    int w = std::max(1, static_cast<int>(cr.right - cr.left));
    int h = std::max(1, static_cast<int>(cr.bottom - cr.top));

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, memBmp);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        hits_.clear();
        const float s = dpiScale_;
        paintBackground(g, w, h);
        ensurePreviewRendered();

        auto addHit = [&](const Gdiplus::RectF& r, HitAction act, int param = 0, float vmin = 0.0f, float vmax = 1.0f) -> int {
            int idx = static_cast<int>(hits_.size());
            hits_.push_back(HitZone{r, act, param, vmin, vmax});
            return idx;
        };

        const Gdiplus::Color cAccent = argb(255, 62, 232, 181);
        const Gdiplus::Color cCyan = argb(255, 56, 189, 248);
        const Gdiplus::Color cText = argb(255, 240, 245, 250);
        const Gdiplus::Color cMuted = argb(255, 148, 162, 178);
        const Gdiplus::Color cGlass = argb(196, 17, 22, 31);
        const Gdiplus::Color cBorder = argb(46, 255, 255, 255);

        Gdiplus::Font fLogo(L"Segoe UI", 16.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fH2(L"Segoe UI", 13.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fBody(L"Segoe UI", 12.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fSmall(L"Segoe UI", 11.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fMono(L"Consolas", 11.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

        Gdiplus::StringFormat sfL; sfL.SetAlignment(Gdiplus::StringAlignmentNear); sfL.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::StringFormat sfC; sfC.SetAlignment(Gdiplus::StringAlignmentCenter); sfC.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::StringFormat sfR; sfR.SetAlignment(Gdiplus::StringAlignmentFar); sfR.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        Gdiplus::SolidBrush brText(cText), brMuted(cMuted), brAccent(cAccent);

        // =====================================================================
        // 1. TOP CUSTOM TITLEBAR (54px)
        // =====================================================================
        Gdiplus::RectF badgeR(16.0f * s, 12.0f * s, 30.0f * s, 30.0f * s);
        Gdiplus::LinearGradientBrush brLogo(badgeR, cAccent, cCyan, 45.0f);
        fillRoundRect(g, brLogo, badgeR, 8.0f * s);
        Gdiplus::SolidBrush brDark(argb(255, 10, 14, 20));
        g.DrawString(L">_", -1, &fMono, badgeR, &sfC, &brDark);
        g.DrawString(L"AsciiForge", -1, &fLogo, Gdiplus::RectF(54.0f * s, 10.0f * s, 130.0f * s, 26.0f * s), &sfL, &brText);
        g.DrawString(L"Wallpaper Engine ASCII Studio", -1, &fSmall, Gdiplus::RectF(54.0f * s, 30.0f * s, 220.0f * s, 18.0f * s), &sfL, &brMuted);

        // Window controls on far right
        float wcX = w - 120.0f * s;
        for (int b = 0; b < 3; ++b) {
            Gdiplus::RectF br(wcX + b * 36.0f * s, 12.0f * s, 30.0f * s, 28.0f * s);
            HitAction act = (b == 0) ? HitAction::TitleMinimize : (b == 1 ? HitAction::TitleMaximize : HitAction::TitleClose);
            int hi = addHit(br, act);
            bool hov = (hoverIdx_ == hi);
            if (hov) {
                Gdiplus::SolidBrush hb(b == 2 ? argb(210, 239, 68, 68) : argb(40, 255, 255, 255));
                fillRoundRect(g, hb, br, 7.0f * s);
            }
            const wchar_t* sym = (b == 0) ? L"—" : (b == 1 ? L"□" : L"✕");
            Gdiplus::SolidBrush sb(hov ? cText : cMuted);
            g.DrawString(sym, -1, &fBody, br, &sfC, &sb);
        }

        // Status Pills (WE, FFmpeg, Lang)
        float pillRight = wcX - 14.0f * s;
        auto drawPill = [&](float pw, const std::wstring& txt, Gdiplus::Color col, HitAction act) {
            pillRight -= pw;
            Gdiplus::RectF pr(pillRight, 14.0f * s, pw, 26.0f * s);
            int hi = addHit(pr, act);
            bool hov = (hoverIdx_ == hi);
            Gdiplus::SolidBrush fill(argb(hov ? 44 : 26, col.GetR(), col.GetG(), col.GetB()));
            fillRoundRect(g, fill, pr, 13.0f * s);
            Gdiplus::Pen pen(argb(95, col.GetR(), col.GetG(), col.GetB()), 1.0f);
            drawRoundRect(g, pen, pr, 13.0f * s);
            Gdiplus::SolidBrush tb(col);
            g.DrawString(txt.c_str(), -1, &fSmall, pr, &sfC, &tb);
            pillRight -= 8.0f * s;
        };
        drawPill(46.0f * s, langRu_ ? L"RU" : L"EN", cText, HitAction::ToggleLang);
        drawPill(118.0f * s, ff_.valid ? L"● FFmpeg OK" : tr(L"⬇ Установить FFmpeg", L"⬇ Install FFmpeg"),
                 ff_.valid ? cAccent : argb(255, 248, 113, 113), HitAction::InstallFfmpeg);
        drawPill(178.0f * s,
                 we_.found ? (tr(L"● Wallpaper Engine ✓", L"● Wallpaper Engine ✓"))
                           : tr(L"📁 Найти Wallpaper Engine", L"📁 Locate Wallpaper Engine"),
                 we_.found ? cCyan : argb(255, 251, 191, 36), HitAction::BrowseWeDir);

        // Subtle separator
        Gdiplus::Pen sepPen(argb(28, 255, 255, 255), 1.0f);
        g.DrawLine(&sepPen, 16.0f * s, 54.0f * s, static_cast<float>(w) - 16.0f * s, 54.0f * s);

        // =====================================================================
        // 2. LEFT STUDIO WORKSPACE & RIGHT CONTROL DOCK
        // =====================================================================
        const float rightW = 382.0f * s;
        const float gap = 14.0f * s;
        const float leftX = 16.0f * s;
        const float leftW = std::max(460.0f * s, static_cast<float>(w) - rightW - leftX - gap - 16.0f * s);
        const float rightX = leftX + leftW + gap;
        const float bodyTop = 64.0f * s;
        const float bodyH = static_cast<float>(h) - bodyTop - 16.0f * s;

        // Top Bar inside Left Workspace (Title input + Video open buttons)
        Gdiplus::RectF topCard(leftX, bodyTop, leftW, 44.0f * s);
        fillRoundRect(g, Gdiplus::SolidBrush(cGlass), topCard, 12.0f * s);
        drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), topCard, 12.0f * s);
        g.DrawString(tr(L"Название обоев:", L"Title:").c_str(), -1, &fSmall,
                     Gdiplus::RectF(leftX + 12.0f * s, bodyTop, 116.0f * s, 44.0f * s), &sfL, &brMuted);

        // Demo + Open Video buttons on right of top card
        Gdiplus::RectF openBtnR(leftX + leftW - 142.0f * s, bodyTop + 7.0f * s, 132.0f * s, 30.0f * s);
        int openHi = addHit(openBtnR, HitAction::OpenVideo);
        fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == openHi ? argb(65, 56, 189, 248) : argb(38, 56, 189, 248)), openBtnR, 8.0f * s);
        drawRoundRect(g, Gdiplus::Pen(argb(120, 56, 189, 248), 1.0f), openBtnR, 8.0f * s);
        g.DrawString(tr(L"📂 Выбрать видео", L"📂 Open Video").c_str(), -1, &fSmall, openBtnR, &sfC, &brText);

        Gdiplus::RectF demoBtnR(openBtnR.X - 96.0f * s, bodyTop + 7.0f * s, 88.0f * s, 30.0f * s);
        int demoHi = addHit(demoBtnR, HitAction::DemoPreview);
        fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == demoHi ? argb(40, 255, 255, 255) : argb(20, 255, 255, 255)), demoBtnR, 8.0f * s);
        g.DrawString(tr(L"✦ Демо", L"✦ Demo").c_str(), -1, &fSmall, demoBtnR, &sfC, &brMuted);

        // =====================================================================
        // 3. INTERACTIVE SPLIT-COMPARE PREVIEW VIEWPORT
        // =====================================================================
        const float footerH = 104.0f * s;
        const float prevCardY = bodyTop + 54.0f * s;
        const float prevCardH = std::max(240.0f * s, bodyH - 54.0f * s - footerH - 12.0f * s);
        Gdiplus::RectF prevCard(leftX, prevCardY, leftW, prevCardH);
        fillRoundRect(g, Gdiplus::SolidBrush(cGlass), prevCard, 14.0f * s);
        drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), prevCard, 14.0f * s);

        // 16:9 viewport centered inside prevCard
        const float pad = 12.0f * s;
        const float ctrlBarH = 38.0f * s;
        float availW = prevCard.Width - pad * 2;
        float availH = prevCard.Height - pad * 2 - ctrlBarH;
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

            // Draw right side (Full ASCII output) clipped cleanly
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            g.SetClip(Gdiplus::RectF(splitX, vpY, (vpX + vpW) - splitX, vpH));
            g.DrawImage(asciiBmp_.get(), viewportRect_, 0.0f, 0.0f, static_cast<float>(kPrevW), static_cast<float>(kPrevH), Gdiplus::UnitPixel);

            // Draw left side (Original video)
            g.SetClip(Gdiplus::RectF(vpX, vpY, splitX - vpX, vpH));
            g.DrawImage(origBmp_.get(), viewportRect_, 0.0f, 0.0f, static_cast<float>(kPrevW), static_cast<float>(kPrevH), Gdiplus::UnitPixel);
            g.ResetClip();

            // Viewport border
            drawRoundRect(g, Gdiplus::Pen(argb(70, 255, 255, 255), 1.0f), viewportRect_, 6.0f * s);

            // Split divider line & draggable handle
            Gdiplus::Pen divPen(cAccent, 2.0f);
            g.DrawLine(&divPen, splitX, vpY, splitX, vpY + vpH);
            Gdiplus::RectF handleR(splitX - 14.0f * s, vpY + vpH * 0.5f - 18.0f * s, 28.0f * s, 36.0f * s);
            addHit(Gdiplus::RectF(vpX, vpY, vpW, vpH), HitAction::SplitDivider, 0, 0.0f, 1.0f);
            fillRoundRect(g, Gdiplus::SolidBrush(argb(235, 16, 22, 30)), handleR, 10.0f * s);
            drawRoundRect(g, Gdiplus::Pen(cAccent, 1.5f), handleR, 10.0f * s);
            g.DrawString(L"⇄", -1, &fBody, handleR, &sfC, &brAccent);

            // Side badges ("Original" vs "ASCII Preview")
            Gdiplus::RectF bLeft(vpX + 10.0f * s, vpY + 10.0f * s, 96.0f * s, 22.0f * s);
            fillRoundRect(g, Gdiplus::SolidBrush(argb(175, 10, 14, 20)), bLeft, 6.0f * s);
            g.DrawString(isProceduralDemo_ ? L"DEMO IN" : L"ORIGINAL", -1, &fSmall, bLeft, &sfC, &brMuted);

            Gdiplus::RectF bRight(vpX + vpW - 110.0f * s, vpY + 10.0f * s, 100.0f * s, 22.0f * s);
            fillRoundRect(g, Gdiplus::SolidBrush(argb(175, 10, 14, 20)), bRight, 6.0f * s);
            g.DrawString(L"ASCII OUTPUT", -1, &fSmall, bRight, &sfC, &brAccent);
        }

        // Preview Control Strip (Play/Pause, Scrubber, Media Meta)
        float cbY = prevCard.Y + prevCard.Height - ctrlBarH;
        Gdiplus::RectF playR(prevCard.X + 14.0f * s, cbY + 4.0f * s, 32.0f * s, 26.0f * s);
        int playHi = addHit(playR, HitAction::PlayPause);
        fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == playHi ? argb(50, 62, 232, 181) : argb(26, 255, 255, 255)), playR, 7.0f * s);
        g.DrawString(playingPreview_ ? L"⏸" : L"▶", -1, &fSmall, playR, &sfC, &brText);

        std::wstring metaTxt;
        if (!videoPath_.empty() && mediaInfo_.valid) {
            wchar_t mb[128];
            swprintf_s(mb, L"%dx%d • %.0f FPS • %s", mediaInfo_.width, mediaInfo_.height, mediaInfo_.fps,
                       formatDuration(mediaInfo_.durationSec).c_str());
            metaTxt = mb;
        } else {
            metaTxt = tr(L"Перетащите .mp4 / .mov / .mkv / .gif в окно", L"Drag & drop .mp4 / .mov / .mkv / .gif here");
        }
        float metaW = 240.0f * s;
        g.DrawString(metaTxt.c_str(), -1, &fSmall,
                     Gdiplus::RectF(prevCard.X + prevCard.Width - metaW - 14.0f * s, cbY, metaW, ctrlBarH - 6.0f * s), &sfR, &brMuted);

        // Timeline Scrubber
        float scrubX = playR.X + playR.Width + 12.0f * s;
        float scrubW = std::max(80.0f * s, prevCard.X + prevCard.Width - metaW - 24.0f * s - scrubX);
        Gdiplus::RectF scrubHit(scrubX, cbY + 4.0f * s, scrubW, 26.0f * s);
        addHit(scrubHit, HitAction::ScrubBar, 0, 0.0f, 1.0f);
        Gdiplus::RectF trackR(scrubX, cbY + 15.0f * s, scrubW, 4.0f * s);
        fillRoundRect(g, Gdiplus::SolidBrush(argb(45, 255, 255, 255)), trackR, 2.0f * s);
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
        Gdiplus::RectF fillR(scrubX, cbY + 15.0f * s, std::max(4.0f * s, scrubW * frac), 4.0f * s);
        fillRoundRect(g, Gdiplus::SolidBrush(cAccent), fillR, 2.0f * s);
        float knobX = scrubX + scrubW * frac;
        g.FillEllipse(&brAccent, knobX - 5.5f * s, cbY + 11.5f * s, 11.0f * s, 11.0f * s);

        // =====================================================================
        // 4. BOTTOM ACTION & RENDER PROGRESS DOCK
        // =====================================================================
        float actY = prevCardY + prevCardH + 10.0f * s;
        Gdiplus::RectF actCard(leftX, actY, leftW, footerH);
        fillRoundRect(g, Gdiplus::SolidBrush(cGlass), actCard, 14.0f * s);
        drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), actCard, 14.0f * s);

        // Top progress / status row inside action dock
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
                     Gdiplus::RectF(leftX + 14.0f * s, actY + 8.0f * s, leftW - 28.0f * s, 20.0f * s), &sfL,
                     renderOk_ ? &brAccent : &brText);

        // Progress bar track
        Gdiplus::RectF pTrack(leftX + 14.0f * s, actY + 32.0f * s, leftW - 28.0f * s, 6.0f * s);
        fillRoundRect(g, Gdiplus::SolidBrush(argb(35, 255, 255, 255)), pTrack, 3.0f * s);
        if (pctDone > 0.005f) {
            Gdiplus::RectF pFill(pTrack.X, pTrack.Y, pTrack.Width * pctDone, pTrack.Height);
            Gdiplus::LinearGradientBrush pg(pFill, cAccent, cCyan, 0.0f);
            fillRoundRect(g, pg, pFill, 3.0f * s);
        }

        // Action buttons row
        float btnY = actY + 48.0f * s;
        float btnH = 42.0f * s;
        bool isRend = rendering_.load();
        float mainBtnW = (!lastProjectDir_.empty() && !isRend) ? (leftW * 0.50f) : (leftW * 0.62f);
        Gdiplus::RectF mainBtn(leftX + 14.0f * s, btnY, mainBtnW, btnH);
        int mainHi = addHit(mainBtn, HitAction::ApplyToWe);

        if (isRend) {
            fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == mainHi ? argb(230, 239, 68, 68) : argb(190, 220, 38, 38)), mainBtn, 10.0f * s);
            g.DrawString(tr(L"✕ Отменить рендер", L"✕ Cancel Render").c_str(), -1, &fH2, mainBtn, &sfC, &brText);
        } else {
            Gdiplus::LinearGradientBrush grad(mainBtn,
                hoverIdx_ == mainHi ? argb(255, 76, 245, 194) : cAccent,
                hoverIdx_ == mainHi ? argb(255, 72, 205, 255) : cCyan, 15.0f);
            fillRoundRect(g, grad, mainBtn, 10.0f * s);
            g.DrawString(we_.found ? tr(L"⚡ Сгенерировать и поставить в Wallpaper Engine", L"⚡ Generate & Apply to Wallpaper Engine").c_str()
                                   : tr(L"⚡ Сгенерировать проект Wallpaper Engine", L"⚡ Generate Wallpaper Engine Project").c_str(),
                         -1, &fH2, mainBtn, &sfC, &brDark);
        }

        float secX = mainBtn.X + mainBtn.Width + 10.0f * s;
        float remW = (leftX + leftW - 14.0f * s) - secX;
        if (!lastProjectDir_.empty() && !isRend) {
            float expW = remW * 0.56f;
            Gdiplus::RectF expBtn(secX, btnY, expW, btnH);
            int expHi = addHit(expBtn, HitAction::ExportMp4);
            fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == expHi ? argb(46, 255, 255, 255) : argb(26, 255, 255, 255)), expBtn, 10.0f * s);
            drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), expBtn, 10.0f * s);
            g.DrawString(tr(L"💾 Экспорт MP4", L"💾 Export MP4").c_str(), -1, &fBody, expBtn, &sfC, &brText);

            Gdiplus::RectF fldBtn(secX + expW + 8.0f * s, btnY, remW - expW - 8.0f * s, btnH);
            int fldHi = addHit(fldBtn, HitAction::OpenOutputFolder);
            fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == fldHi ? argb(46, 255, 255, 255) : argb(26, 255, 255, 255)), fldBtn, 10.0f * s);
            drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), fldBtn, 10.0f * s);
            g.DrawString(tr(L"📁 Папка", L"📁 Folder").c_str(), -1, &fBody, fldBtn, &sfC, &brText);
        } else {
            Gdiplus::RectF expBtn(secX, btnY, remW, btnH);
            int expHi = addHit(expBtn, HitAction::ExportMp4);
            fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == expHi ? argb(46, 255, 255, 255) : argb(26, 255, 255, 255)), expBtn, 10.0f * s);
            drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), expBtn, 10.0f * s);
            g.DrawString(tr(L"💾 Сохранить как MP4", L"💾 Export MP4").c_str(), -1, &fBody, expBtn, &sfC, &brText);
        }

        // =====================================================================
        // 5. RIGHT CONTROL DOCK (Presets, Typography, Image, Colors, Output)
        // =====================================================================
        Gdiplus::RectF dockR(rightX, bodyTop, rightW, bodyH);
        fillRoundRect(g, Gdiplus::SolidBrush(cGlass), dockR, 14.0f * s);
        drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), dockR, 14.0f * s);

        float rx = rightX + 14.0f * s;
        float rw = rightW - 28.0f * s;
        float ry = bodyTop + 12.0f * s;

        // Section 1: Style Presets (2 cols x 3 rows)
        g.DrawString(tr(L"СТИЛЬ ASCII", L"ASCII STYLE PRESET").c_str(), -1, &fSmall,
                     Gdiplus::RectF(rx, ry, rw, 16.0f * s), &sfL, &brMuted);
        ry += 20.0f * s;

        struct PItem { AsciiPreset id; const wchar_t* ru; const wchar_t* en; uint32_t dot1; uint32_t dot2; };
        static constexpr PItem kPresets[] = {
            {AsciiPreset::SilverTerminal, L"Silver Term", L"Silver Term", 0x141819, 0xDCE4E6},
            {AsciiPreset::MatrixPhosphor, L"Matrix Neon", L"Matrix Neon", 0x060D08, 0x35FF78},
            {AsciiPreset::TrueColorCinema, L"TrueColor",  L"TrueColor",   0x090C11, 0xFF6B6B},
            {AsciiPreset::CyberNeon,      L"Cyber Duo",   L"Cyber Duo",   0x090C16, 0x2DF0FF},
            {AsciiPreset::AmberCRT,       L"Amber CRT",   L"Amber CRT",   0x110B05, 0xFFB53D},
            {AsciiPreset::MinimalInk,     L"Paper Ink",   L"Paper Ink",   0xEAECE8, 0x1A1E21},
        };
        float pBtnW = (rw - 8.0f * s) * 0.5f;
        float pBtnH = 30.0f * s;
        for (int i = 0; i < 6; ++i) {
            int col = i % 2;
            int row = i / 2;
            Gdiplus::RectF pr(rx + col * (pBtnW + 8.0f * s), ry + row * (pBtnH + 6.0f * s), pBtnW, pBtnH);
            int hi = addHit(pr, HitAction::PresetBtn, static_cast<int>(kPresets[i].id));
            bool sel = (cfg_.preset == kPresets[i].id);
            fillRoundRect(g, Gdiplus::SolidBrush(sel ? argb(42, 62, 232, 181) : (hoverIdx_ == hi ? argb(32, 255, 255, 255) : argb(16, 255, 255, 255))), pr, 8.0f * s);
            drawRoundRect(g, Gdiplus::Pen(sel ? cAccent : argb(30, 255, 255, 255), sel ? 1.5f : 1.0f), pr, 8.0f * s);
            Gdiplus::SolidBrush d1(rgbColor(kPresets[i].dot1));
            Gdiplus::SolidBrush d2(rgbColor(kPresets[i].dot2));
            g.FillEllipse(&d1, pr.X + 8.0f * s, pr.Y + 9.0f * s, 12.0f * s, 12.0f * s);
            g.FillEllipse(&d2, pr.X + 15.0f * s, pr.Y + 9.0f * s, 12.0f * s, 12.0f * s);
            Gdiplus::SolidBrush tb(sel ? cText : cMuted);
            g.DrawString(tr(kPresets[i].ru, kPresets[i].en).c_str(), -1, &fSmall,
                         Gdiplus::RectF(pr.X + 32.0f * s, pr.Y, pr.Width - 36.0f * s, pr.Height), &sfL, &tb);
        }
        ry += 3.0f * (pBtnH + 6.0f * s) + 8.0f * s;

        // Section 2: Charset & Font Cycles
        auto drawCycleChip = [&](const Gdiplus::RectF& r, const std::wstring& label, const std::wstring& val, HitAction act) {
            int hi = addHit(r, act);
            fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == hi ? argb(32, 255, 255, 255) : argb(18, 255, 255, 255)), r, 8.0f * s);
            drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), r, 8.0f * s);
            g.DrawString(label.c_str(), -1, &fSmall, Gdiplus::RectF(r.X + 10.0f * s, r.Y, r.Width * 0.48f, r.Height), &sfL, &brMuted);
            g.DrawString(val.c_str(), -1, &fSmall, Gdiplus::RectF(r.X + r.Width * 0.46f, r.Y, r.Width * 0.54f - 10.0f * s, r.Height), &sfR, &brAccent);
        };

        auto charsetLabel = [&]() -> std::wstring {
            switch (cfg_.charset) {
                case CharsetPreset::ClassicDense: return L"Classic 42";
                case CharsetPreset::Bourke70:     return L"Bourke 70";
                case CharsetPreset::CleanShort:   return L"Minimal 10";
                case CharsetPreset::BlockShades:  return L"Blocks ░▒▓█";
                case CharsetPreset::BinaryBits:   return L"Binary 01";
                case CharsetPreset::Custom:       return L"Custom";
            }
            return L"Classic";
        };

        drawCycleChip(Gdiplus::RectF(rx, ry, pBtnW, 28.0f * s), tr(L"Символы", L"Chars"), charsetLabel(), HitAction::CharsetCycle);
        drawCycleChip(Gdiplus::RectF(rx + pBtnW + 8.0f * s, ry, pBtnW, 28.0f * s), tr(L"Шрифт", L"Font"), cfg_.fontName, HitAction::FontCycle);
        ry += 36.0f * s;

        // Section 3: Fine Sliders
        auto drawSlider = [&](const std::wstring& label, const std::wstring& valStr, float val, float vmin, float vmax, HitAction act) {
            g.DrawString(label.c_str(), -1, &fSmall, Gdiplus::RectF(rx, ry, rw * 0.65f, 16.0f * s), &sfL, &brMuted);
            g.DrawString(valStr.c_str(), -1, &fSmall, Gdiplus::RectF(rx + rw * 0.55f, ry, rw * 0.45f, 16.0f * s), &sfR, &brText);
            ry += 17.0f * s;
            Gdiplus::RectF hitR(rx, ry, rw, 16.0f * s);
            addHit(hitR, act, 0, vmin, vmax);
            Gdiplus::RectF trk(rx, ry + 6.0f * s, rw, 4.0f * s);
            fillRoundRect(g, Gdiplus::SolidBrush(argb(38, 255, 255, 255)), trk, 2.0f * s);
            float t = std::clamp((val - vmin) / std::max(0.0001f, vmax - vmin), 0.0f, 1.0f);
            Gdiplus::RectF fl(rx, ry + 6.0f * s, std::max(4.0f * s, rw * t), 4.0f * s);
            fillRoundRect(g, Gdiplus::SolidBrush(cAccent), fl, 2.0f * s);
            g.FillEllipse(&brText, rx + rw * t - 5.5f * s, ry + 2.5f * s, 11.0f * s, 11.0f * s);
            ry += 22.0f * s;
        };

        int outW = 1920, outH = 1080;
        resolveOutputDims(cfg_, mediaInfo_, outW, outH);
        int gCols = 0, gRows = 0, gCw = 0, gCh = 0;
        af::render::computeGridDims(cfg_, outW, outH, gCols, gRows, gCw, gCh);

        wchar_t buf[64];
        swprintf_s(buf, L"%d px (%dx%d)", cfg_.cellHeight, gCols, gRows);
        drawSlider(tr(L"Размер ячейки / Сетка", L"Cell Size / Grid"), buf, static_cast<float>(cfg_.cellHeight), 8.0f, 28.0f, HitAction::SliderCellH);

        swprintf_s(buf, L"%+d%%", static_cast<int>(std::round(cfg_.brightness * 100.0f)));
        drawSlider(tr(L"Яркость", L"Brightness"), buf, cfg_.brightness, -0.40f, 0.40f, HitAction::SliderBright);

        swprintf_s(buf, L"%.2fx", cfg_.contrast);
        drawSlider(tr(L"Контраст", L"Contrast"), buf, cfg_.contrast, 0.50f, 2.40f, HitAction::SliderContrast);

        swprintf_s(buf, L"%.2f", cfg_.gamma);
        drawSlider(tr(L"Гамма", L"Gamma"), buf, cfg_.gamma, 0.50f, 2.20f, HitAction::SliderGamma);

        swprintf_s(buf, L"%d%%", static_cast<int>(std::round(cfg_.edgeBoost * 100.0f)));
        drawSlider(tr(L"Резкость контуров (Edge)", L"Edge Boost"), buf, cfg_.edgeBoost, 0.0f, 1.0f, HitAction::SliderEdge);

        ry += 4.0f * s;

        // Section 4: Color Swatches & Mode
        auto colorModeStr = [&]() -> std::wstring {
            switch (cfg_.colorMode) {
                case ColorMode::LumaShadedMono:  return tr(L"Моно", L"Mono");
                case ColorMode::TrueColor:       return L"TrueColor";
                case ColorMode::GradientDuotone: return tr(L"Дуотон", L"Duotone");
            }
            return L"Mono";
        };
        float swW = 72.0f * s;
        float cmW = rw - swW * 2 - 12.0f * s;
        drawCycleChip(Gdiplus::RectF(rx, ry, cmW, 28.0f * s), tr(L"Цвет", L"Color"), colorModeStr(), HitAction::ColorModeCycle);

        auto drawSwatch = [&](float sx, const wchar_t* lbl, uint32_t rgbVal, HitAction act) {
            Gdiplus::RectF r(sx, ry, swW, 28.0f * s);
            int hi = addHit(r, act);
            fillRoundRect(g, Gdiplus::SolidBrush(hoverIdx_ == hi ? argb(36, 255, 255, 255) : argb(18, 255, 255, 255)), r, 8.0f * s);
            drawRoundRect(g, Gdiplus::Pen(cBorder, 1.0f), r, 8.0f * s);
            Gdiplus::RectF crBox(sx + 6.0f * s, ry + 6.0f * s, 16.0f * s, 16.0f * s);
            fillRoundRect(g, Gdiplus::SolidBrush(rgbColor(rgbVal)), crBox, 4.0f * s);
            drawRoundRect(g, Gdiplus::Pen(argb(90, 255, 255, 255), 1.0f), crBox, 4.0f * s);
            g.DrawString(lbl, -1, &fSmall, Gdiplus::RectF(sx + 24.0f * s, ry, swW - 26.0f * s, 28.0f * s), &sfC, &brText);
        };
        drawSwatch(rx + cmW + 6.0f * s, L"BG", cfg_.bgRgb, HitAction::PickBgColor);
        drawSwatch(rx + cmW + swW + 12.0f * s, L"FG", cfg_.fgRgb, HitAction::PickFgColor);
        ry += 36.0f * s;

        // Section 5: Effect Toggles (2 rows of compact chips)
        struct TogItem { const wchar_t* ru; const wchar_t* en; bool on; HitAction act; };
        TogItem togs[] = {
            {L"Сканлайны", L"Scanlines", cfg_.scanlines, HitAction::ToggleScanlines},
            {L"Свечение",  L"Bloom",     cfg_.bloom,     HitAction::ToggleBloom},
            {L"Дизеринг",  L"Dither",    cfg_.orderedDither, HitAction::ToggleDither},
            {L"Инверсия",  L"Invert",    cfg_.invert,    HitAction::ToggleInvert},
            {L"Без полос", L"Fill 16:9", cfg_.fillFrame, HitAction::ToggleFill},
            {L"Звук",      L"Audio",     cfg_.keepAudio, HitAction::ToggleAudio},
        };
        float tw = (rw - 12.0f * s) / 3.0f;
        for (int i = 0; i < 6; ++i) {
            int col = i % 3;
            int row = i / 3;
            Gdiplus::RectF trR(rx + col * (tw + 6.0f * s), ry + row * 30.0f * s, tw, 24.0f * s);
            int hi = addHit(trR, togs[i].act);
            bool on = togs[i].on;
            fillRoundRect(g, Gdiplus::SolidBrush(on ? argb(42, 62, 232, 181) : (hoverIdx_ == hi ? argb(28, 255, 255, 255) : argb(14, 255, 255, 255))), trR, 7.0f * s);
            drawRoundRect(g, Gdiplus::Pen(on ? cAccent : argb(26, 255, 255, 255), 1.0f), trR, 7.0f * s);
            Gdiplus::SolidBrush tb(on ? cText : cMuted);
            g.DrawString(tr(togs[i].ru, togs[i].en).c_str(), -1, &fSmall, trR, &sfC, &tb);
        }
        ry += 66.0f * s;

        // Section 6: Resolution & FPS
        auto resStr = [&]() -> std::wstring {
            switch (cfg_.resolution) {
                case OutputResolution::FHD1080: return L"1920x1080";
                case OutputResolution::QHD1440: return L"2560x1440";
                case OutputResolution::UHD4K:   return L"3840x2160";
                case OutputResolution::MatchSource: return tr(L"Исходное", L"Source");
            }
            return L"1080p";
        };
        std::wstring fpsStr = (cfg_.targetFps > 0) ? (std::to_wstring(cfg_.targetFps) + L" FPS") : tr(L"Исходн.", L"Source");
        drawCycleChip(Gdiplus::RectF(rx, ry, pBtnW, 28.0f * s), tr(L"Формат", L"Res"), resStr(), HitAction::CycleResolution);
        drawCycleChip(Gdiplus::RectF(rx + pBtnW + 8.0f * s, ry, pBtnW, 28.0f * s), L"FPS", fpsStr, HitAction::CycleFps);
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDc);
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
            double dur = std::max(0.2, mi.durationSec);
            for (int i = 0; i < count && !shuttingDown_.load(); ++i) {
                double ts = (count > 1) ? (dur * 0.04 + (dur * 0.90) * (static_cast<double>(i) / (count - 1))) : 0.0;
                std::vector<uint8_t> fr;
                if (af::media::extractRgbFrame(ff_, path, ts, kPrevW, kPrevH, fillNow, fr)) {
                    frames.push_back(std::move(fr));
                }
            }
        }
        if (shuttingDown_.load()) return;
        {
            std::lock_guard<std::mutex> lk(mu_);
            mediaInfo_ = mi;
            if (!frames.empty()) {
                isProceduralDemo_ = false;
                previewFrames_ = std::move(frames);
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
    std::wstring outDir;
    std::wstring mp4Path;

    if (installToWe && we_.found) {
        outDir = af::we::ensureUniqueProjectDir(we_.projectsDir, wallpaperTitle_, true);
        mp4Path = (fs::path(outDir) / L"wallpaper.mp4").wstring();
    } else {
        // Browse output folder for standalone WE folder or MP4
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
        outDir = af::we::ensureUniqueProjectDir(dirBuf, wallpaperTitle_, true);
        mp4Path = (fs::path(outDir) / L"wallpaper.mp4").wstring();
    }

    std::wstring jpgPath = (fs::path(outDir) / L"preview.jpg").wstring();
    std::wstring srcName = fs::path(videoPath_).filename().wstring();
    af::we::writeVideoProjectJson(outDir, wallpaperTitle_, srcName);

    if (renderThread_.joinable()) renderThread_.join();
    cancelRender_.store(false);
    rendering_.store(true);
    {
        std::lock_guard<std::mutex> lk(mu_);
        renderOk_ = false;
        renderProg_ = RenderProgress{};
        statusBanner_ = tr(L"Запуск рендера...", L"Starting render...");
    }
    InvalidateRect(hwnd_, nullptr, FALSE);

    AsciiConfig cfgSnap = cfg_;
    MediaInfo miSnap = mediaInfo_;
    std::wstring inPath = videoPath_;
    std::wstring titleSnap = wallpaperTitle_;
    WeInfo weSnap = we_;

    renderThread_ = std::thread([this, cfgSnap, miSnap, inPath, outDir, mp4Path, jpgPath, srcName, titleSnap, weSnap, installToWe]() {
        std::string err;
        bool ok = af::render::renderVideoToMp4(
            ff_, inPath, miSnap, cfgSnap, mp4Path, jpgPath, cancelRender_,
            [this](const RenderProgress& rp) {
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    renderProg_ = rp;
                }
                if (hwnd_) PostMessageW(hwnd_, WM_APP_RENDER_PROGRESS, 0, 0);
            },
            &err);

        if (ok) {
            af::we::writeVideoProjectJson(outDir, titleSnap, srcName);
            if (installToWe && weSnap.found) {
                af::we::applyWallpaper(weSnap, mp4Path, true);
            }
        }

        if (shuttingDown_.load()) return;
        {
            std::lock_guard<std::mutex> lk(mu_);
            renderOk_ = ok;
            if (ok) {
                lastOutputMp4_ = mp4Path;
                lastProjectDir_ = outDir;
                statusBanner_ = (installToWe && weSnap.found)
                    ? tr(L"✓ Готово! ASCII-обои сгенерированы и применены в Wallpaper Engine!",
                         L"✓ Done! ASCII wallpaper generated & applied in Wallpaper Engine!")
                    : tr(L"✓ Готово! Обои и проект сохранены в выбранную папку.",
                         L"✓ Done! Wallpaper & WE project saved to folder.");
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
            SetBkColor(hdc, RGB(18, 24, 34));
            return reinterpret_cast<LRESULT>(titleBgBrush_);
        }

        case WM_SIZE:
            updateTitleEditRect();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = static_cast<LONG>(1040 * dpiScale_);
            mmi->ptMinTrackSize.y = static_cast<LONG>(680 * dpiScale_);
            return 0;
        }

        case WM_TIMER:
            if (wp == TIMER_ANIM) {
                bgPhase_ += 0.03f;
                if (playingPreview_ && previewFrames_.size() > 1) {
                    static int tick = 0;
                    if (++tick >= 4) { // ~7.5 preview FPS smoothly scrubbing through cached keyframes
                        tick = 0;
                        std::lock_guard<std::mutex> lk(mu_);
                        previewIdx_ = (previewIdx_ + 1) % previewFrames_.size();
                        invalidatePreview();
                    }
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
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
                splitRatio_ = (splitRatio_ > 0.1f && splitRatio_ < 0.9f) ? 0.0f : (splitRatio_ <= 0.1f ? 0.5f : 0.30f);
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
                    case HitAction::ToggleLang:    langRu_ = !langRu_; InvalidateRect(hwnd_, nullptr, FALSE); return 0;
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
                        int nxt = (static_cast<int>(cfg_.colorMode) + 1) % 3;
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
                    case HitAction::ToggleAudio:     cfg_.keepAudio = !cfg_.keepAudio; InvalidateRect(hwnd_, nullptr, FALSE); return 0;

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

                    case HitAction::ApplyToWe:       startRender(true); return 0;
                    case HitAction::ExportMp4:       startRender(false); return 0;
                    case HitAction::OpenOutputFolder: openOutputFolder(); return 0;
                    default: break;
                }
            }

            // Drag window by top bar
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
