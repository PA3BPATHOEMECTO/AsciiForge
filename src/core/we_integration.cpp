#include "core/we_integration.hpp"
#include <tlhelp32.h>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace af::we {

namespace {

static bool fileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool dirExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static std::wstring checkWeDir(const std::wstring& dir) {
    if (dir.empty()) return {};
    fs::path d(dir);
    if (fileExists((d / L"wallpaper64.exe").wstring())) return (d / L"wallpaper64.exe").wstring();
    if (fileExists((d / L"wallpaper32.exe").wstring())) return (d / L"wallpaper32.exe").wstring();
    return {};
}

static std::set<DWORD> collectWePids(std::wstring* outExePath = nullptr) {
    std::set<DWORD> pids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"wallpaper64.exe") == 0 ||
                _wcsicmp(pe.szExeFile, L"wallpaper32.exe") == 0) {
                pids.insert(pe.th32ProcessID);
                if (outExePath && outExePath->empty()) {
                    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
                    if (hProc) {
                        wchar_t pathBuf[MAX_PATH * 2]{};
                        DWORD sz = MAX_PATH * 2;
                        if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &sz) && sz > 0) {
                            *outExePath = std::wstring(pathBuf, sz);
                        }
                        CloseHandle(hProc);
                    }
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pids;
}

static std::wstring findRunningWeExe(bool& isRunning) {
    std::wstring found;
    auto pids = collectWePids(&found);
    isRunning = !pids.empty();
    return found;
}

struct BlockingCheckCtx {
    const std::set<DWORD>* pids = nullptr;
    bool foundBlocking = false;
};

static BOOL CALLBACK enumWeWindowsCb(HWND hwnd, LPARAM lp) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    auto* ctx = reinterpret_cast<BlockingCheckCtx*>(lp);
    if (!ctx->pids->count(pid)) return TRUE;

    wchar_t title[256]{};
    GetWindowTextW(hwnd, title, 256);
    std::wstring t(title);
    if (t.find(L"Safe Start") != std::wstring::npos ||
        t.find(L"Safe Mode") != std::wstring::npos ||
        t == L"Error" ||
        t.find(L"Безопасный") != std::wstring::npos) {
        ctx->foundBlocking = true;
        return FALSE;
    }
    return TRUE;
}

static bool hasWeBlockingModal() {
    auto pids = collectWePids();
    if (pids.empty()) return false;
    BlockingCheckCtx ctx{&pids, false};
    EnumWindows(enumWeWindowsCb, reinterpret_cast<LPARAM>(&ctx));
    return ctx.foundBlocking;
}

static bool isWeSafeModeSetInConfig(const std::wstring& installDir) {
    if (installDir.empty()) return false;
    fs::path cfg = fs::path(installDir) / L"config.json";
    std::ifstream f(cfg, std::ios::binary);
    if (!f) return false;
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return content.find("\"safemode\" : true") != std::string::npos ||
           content.find("\"safemode\":true") != std::string::npos;
}

static std::wstring readRegString(HKEY root, const wchar_t* subKey, const wchar_t* valueName) {
    HKEY hk = nullptr;
    if (RegOpenKeyExW(root, subKey, 0, KEY_READ, &hk) != ERROR_SUCCESS) return {};
    wchar_t buf[1024]{};
    DWORD bytes = sizeof(buf);
    DWORD type = 0;
    std::wstring res;
    if (RegQueryValueExW(hk, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &bytes) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        res = std::wstring(buf);
    }
    RegCloseKey(hk);
    return res;
}

static std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

static BOOL CALLBACK countMonitorCb(HMONITOR, HDC, LPRECT, LPARAM data) {
    auto* cnt = reinterpret_cast<int*>(data);
    ++(*cnt);
    return TRUE;
}

static bool launchAndWaitControl(const std::wstring& exePath, const std::wstring& args, bool waitForExit) {
    std::wstring cmd = L"\"" + exePath + L"\" " + args;
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi);
    if (!ok) return false;
    if (waitForExit) {
        WaitForSingleObject(pi.hProcess, 5000);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

static bool moveOrCopyReplace(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
    if (!fs::exists(src, ec)) return false;
    if (MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
        return true;
    }
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    return !ec;
}

} // namespace

int monitorCount() {
    int cnt = 0;
    EnumDisplayMonitors(nullptr, nullptr, countMonitorCb, reinterpret_cast<LPARAM>(&cnt));
    return std::max(1, cnt);
}

WeInfo detectWallpaperEngine(const std::wstring& customInstallDir) {
    WeInfo info;
    std::wstring runningExe = findRunningWeExe(info.running);

    auto acceptExe = [&](const std::wstring& exe) -> bool {
        if (exe.empty() || !fileExists(exe)) return false;
        info.exePath = exe;
        info.installDir = fs::path(exe).parent_path().wstring();
        info.projectsDir = (fs::path(info.installDir) / L"projects" / L"myprojects").wstring();
        info.found = true;
        return true;
    };

    if (!customInstallDir.empty()) {
        if (acceptExe(checkWeDir(customInstallDir))) return info;
    }
    if (acceptExe(runningExe)) return info;

    for (const wchar_t* valName : {L"installDirectory", L"installPath", L"InstallDir"}) {
        std::wstring d = readRegString(HKEY_CURRENT_USER, L"Software\\WallpaperEngine", valName);
        if (acceptExe(checkWeDir(d))) return info;
    }

    std::wstring steamDir = readRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath");
    if (steamDir.empty()) steamDir = readRegString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (!steamDir.empty()) {
        if (acceptExe(checkWeDir((fs::path(steamDir) / L"steamapps" / L"common" / L"wallpaper_engine").wstring()))) return info;
        fs::path vdf = fs::path(steamDir) / L"steamapps" / L"libraryfolders.vdf";
        std::ifstream vf(vdf);
        if (vf) {
            std::string line;
            while (std::getline(vf, line)) {
                size_t p = line.find("\"path\"");
                if (p == std::string::npos) continue;
                size_t q1 = line.find('\"', p + 6);
                size_t q2 = (q1 != std::string::npos) ? line.find('\"', q1 + 1) : std::string::npos;
                if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1 + 1) {
                    std::string libPath = line.substr(q1 + 1, q2 - q1 - 1);
                    std::string clean;
                    for (size_t i = 0; i < libPath.size(); ++i) {
                        if (libPath[i] == '\\' && i + 1 < libPath.size() && libPath[i + 1] == '\\') {
                            clean.push_back('\\');
                            ++i;
                        } else {
                            clean.push_back(libPath[i]);
                        }
                    }
                    fs::path cand = fs::path(toWide(clean)) / L"steamapps" / L"common" / L"wallpaper_engine";
                    if (acceptExe(checkWeDir(cand.wstring()))) return info;
                }
            }
        }
    }

    const wchar_t* drives[] = {L"C:", L"D:", L"E:", L"F:", L"G:"};
    const wchar_t* suffixes[] = {
        L"\\Wallpaper Engine",
        L"\\Program Files (x86)\\Steam\\steamapps\\common\\wallpaper_engine",
        L"\\Program Files\\Steam\\steamapps\\common\\wallpaper_engine",
        L"\\SteamLibrary\\steamapps\\common\\wallpaper_engine",
        L"\\Steam\\steamapps\\common\\wallpaper_engine",
        L"\\Games\\Wallpaper Engine"
    };
    for (const wchar_t* drv : drives) {
        if (!dirExists(std::wstring(drv) + L"\\")) continue;
        for (const wchar_t* suf : suffixes) {
            if (acceptExe(checkWeDir(std::wstring(drv) + suf))) return info;
        }
    }
    return info;
}

std::wstring sanitizeFolderName(const std::wstring& title) {
    std::wstring out;
    out.reserve(title.size());
    for (wchar_t ch : title) {
        if (ch < 32 || wcschr(L"<>:\"/\\|?*", ch) != nullptr) {
            out.push_back(L'_');
        } else {
            out.push_back(ch);
        }
    }
    while (!out.empty() && (out.front() == L' ' || out.front() == L'.')) out.erase(out.begin());
    while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) out.pop_back();
    if (out.empty()) out = L"AsciiForge Wallpaper";
    if (out.size() > 72) out.resize(72);
    return out;
}

std::wstring createTempStageDir() {
    std::error_code ec;
    fs::path tmp = fs::temp_directory_path(ec);
    if (ec) tmp = fs::current_path(ec);
    std::wstring uniq = L"AsciiForge_Stage_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());
    fs::path dir = tmp / uniq;
    fs::create_directories(dir, ec);
    return dir.wstring();
}

void removeDirQuietly(const std::wstring& dir) {
    if (dir.empty()) return;
    std::error_code ec;
    fs::remove_all(fs::path(dir), ec);
}

bool commitProjectAtomically(const std::wstring& stageDir,
                             const std::wstring& targetParentDir,
                             const std::wstring& title,
                             const std::wstring& sourceFileName,
                             std::wstring& outProjectDir,
                             std::wstring& outMp4Path) {
    std::error_code ec;
    fs::path sDir(stageDir);
    fs::path srcMp4 = sDir / L"wallpaper.mp4";
    fs::path srcJpg = sDir / L"preview.jpg";
    if (!fs::exists(srcMp4, ec)) return false;

    fs::create_directories(fs::path(targetParentDir), ec);
    std::wstring baseName = sanitizeFolderName(title);

    fs::path dstDir = fs::path(targetParentDir) / baseName;
    for (int attempt = 1; attempt <= 20; ++attempt) {
        fs::path candDir = (attempt == 1) ? dstDir : (fs::path(targetParentDir) / (baseName + L" (" + std::to_wstring(attempt) + L")"));
        fs::create_directories(candDir, ec);
        if (ec) continue;
        fs::path candMp4 = candDir / L"wallpaper.mp4";
        if (moveOrCopyReplace(srcMp4, candMp4)) {
            if (fs::exists(srcJpg, ec)) {
                moveOrCopyReplace(srcJpg, candDir / L"preview.jpg");
            }
            writeVideoProjectJson(candDir.wstring(), title, sourceFileName);
            outProjectDir = candDir.wstring();
            outMp4Path = candMp4.wstring();
            removeDirQuietly(stageDir);
            return true;
        }
    }
    return false;
}

bool writeVideoProjectJson(const std::wstring& projectDir, const std::wstring& title, const std::wstring& sourceFileName) {
    fs::path p = fs::path(projectDir) / L"project.json";
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;

    std::string tUtf8 = toUtf8(title.empty() ? L"AsciiForge Wallpaper" : title);
    std::string desc = "Generated with AsciiForge Studio";
    if (!sourceFileName.empty()) {
        desc += "\nSource: " + toUtf8(sourceFileName);
    }

    std::ostringstream js;
    js << "{\n"
       << "\t\"contentrating\" : \"Everyone\",\n"
       << "\t\"description\" : \"" << jsonEscape(desc) << "\",\n"
       << "\t\"file\" : \"wallpaper.mp4\",\n"
       << "\t\"general\" : \n\t{\n\t\t\"supportsaudioprocessing\" : true\n\t},\n"
       << "\t\"preview\" : \"preview.jpg\",\n"
       << "\t\"tags\" : [ \"Abstract\", \"Technology\" ],\n"
       << "\t\"title\" : \"" << jsonEscape(tUtf8) << "\",\n"
       << "\t\"type\" : \"video\",\n"
       << "\t\"version\" : 0\n"
       << "}\n";

    std::string text = js.str();
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    return f.good();
}

ApplyOutcome applyWallpaper(const WeInfo& we, const std::wstring& targetPath, bool allMonitors) {
    if (!we.found || targetPath.empty()) return ApplyOutcome::Failed;

    bool runningNow = false;
    findRunningWeExe(runningNow);

    // CRITICAL: Never fire -control openWallpaper while Safe Start modal is active or about to open
    // (sending IPC while WE's Safe Start modal pauses monitor initialization causes 0xC0000005 null dereference!)
    if (hasWeBlockingModal()) {
        return ApplyOutcome::SafeStartBlocking;
    }
    if (!runningNow) {
        if (isWeSafeModeSetInConfig(we.installDir)) {
            launchAndWaitControl(we.exePath, L"", false);
            return ApplyOutcome::SafeStartBlocking;
        }
        launchAndWaitControl(we.exePath, L"", false);
        for (int i = 0; i < 16; ++i) {
            Sleep(350);
            if (hasWeBlockingModal()) return ApplyOutcome::SafeStartBlocking;
        }
    }

    // Give WE directory watcher time to index the newly committed project.json before control IPC
    Sleep(600);
    if (hasWeBlockingModal()) return ApplyOutcome::SafeStartBlocking;

    int nMon = allMonitors ? monitorCount() : 1;
    bool ok = true;
    for (int m = 0; m < nMon; ++m) {
        std::wstring args = L"-control openWallpaper -file \"" + targetPath + L"\" -monitor " + std::to_wstring(m);
        if (!launchAndWaitControl(we.exePath, args, true)) ok = false;
        if (m + 1 < nMon) Sleep(650);
    }
    return ok ? ApplyOutcome::Applied : ApplyOutcome::Failed;
}

} // namespace af::we
