#include "core/we_integration.hpp"
#include <tlhelp32.h>
#include <filesystem>
#include <fstream>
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

static std::wstring findRunningWeExe(bool& isRunning) {
    isRunning = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return {};

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    std::wstring found;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"wallpaper64.exe") == 0 ||
                _wcsicmp(pe.szExeFile, L"wallpaper32.exe") == 0) {
                isRunning = true;
                HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
                if (hProc) {
                    wchar_t pathBuf[MAX_PATH * 2]{};
                    DWORD sz = MAX_PATH * 2;
                    if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &sz) && sz > 0) {
                        found = std::wstring(pathBuf, sz);
                    }
                    CloseHandle(hProc);
                }
                if (!found.empty()) break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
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

static bool launchControl(const std::wstring& exePath, const std::wstring& args) {
    std::wstring cmd = L"\"" + exePath + L"\" " + args;
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi);
    if (!ok) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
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
        std::wstring customExe = checkWeDir(customInstallDir);
        if (acceptExe(customExe)) return info;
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
        // Parse libraryfolders.vdf for alternate Steam libraries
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

std::wstring ensureUniqueProjectDir(const std::wstring& baseProjectsDir, const std::wstring& title, bool allowOverwrite) {
    std::wstring clean = sanitizeFolderName(title);
    std::error_code ec;
    fs::create_directories(fs::path(baseProjectsDir), ec);
    fs::path cand = fs::path(baseProjectsDir) / clean;
    if (!allowOverwrite && fs::exists(cand, ec)) {
        for (int i = 2; i < 1000; ++i) {
            fs::path numbered = fs::path(baseProjectsDir) / (clean + L" (" + std::to_wstring(i) + L")");
            if (!fs::exists(numbered, ec)) {
                cand = numbered;
                break;
            }
        }
    }
    fs::create_directories(cand, ec);
    return cand.wstring();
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

bool applyWallpaper(const WeInfo& we, const std::wstring& mp4OrProjectPath, bool allMonitors) {
    if (!we.found || mp4OrProjectPath.empty()) return false;

    bool runningNow = false;
    findRunningWeExe(runningNow);
    if (!runningNow) {
        launchControl(we.exePath, L"");
        Sleep(1800);
    }

    int nMon = allMonitors ? monitorCount() : 1;
    bool ok = true;
    for (int m = 0; m < nMon; ++m) {
        std::wstring args = L"-control openWallpaper -file \"" + mp4OrProjectPath + L"\" -monitor " + std::to_wstring(m);
        if (!launchControl(we.exePath, args)) ok = false;
        if (m + 1 < nMon) Sleep(180);
    }
    return ok;
}

} // namespace af::we
