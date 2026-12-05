#include "ui/studio_window.hpp"

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <objbase.h>
#include <shellapi.h>

namespace {
constexpr UINT_PTR TIMER_SMOKE_EXIT = 9901;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR lpCmdLine, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    Gdiplus::GdiplusStartupInput gpIn{};
    ULONG_PTR gpToken = 0;
    Gdiplus::GdiplusStartup(&gpToken, &gpIn, nullptr);

    bool smokeTest = lpCmdLine && wcsstr(lpCmdLine, L"--smoke-test") != nullptr;
    std::wstring dumpUiPath;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (wcsncmp(argv[i], L"--dump-ui=", 10) == 0) {
                dumpUiPath = argv[i] + 10;
            }
        }
    }

    {
        af::ui::StudioWindow win;
        if (!win.create(hInst, smokeTest, dumpUiPath)) {
            if (argv) LocalFree(argv);
            Gdiplus::GdiplusShutdown(gpToken);
            CoUninitialize();
            return 1;
        }
        win.show();

        if (smokeTest) {
            SetTimer(win.hwnd(), TIMER_SMOKE_EXIT, 1800, nullptr);
        } else if (argv && argc >= 2 && argv[1][0] != L'-') {
            DWORD attr = GetFileAttributesW(argv[1]);
            if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
                win.loadVideoFile(argv[1]);
            }
        }
        if (argv) LocalFree(argv);

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (smokeTest && msg.message == WM_TIMER && msg.wParam == TIMER_SMOKE_EXIT && msg.hwnd == win.hwnd()) {
                PostMessageW(win.hwnd(), WM_CLOSE, 0, 0);
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        win.shutdown();
    }

    Gdiplus::GdiplusShutdown(gpToken);
    CoUninitialize();
    return 0;
}
