#include "core/ffmpeg_pipe.hpp"
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <sstream>

namespace fs = std::filesystem;

namespace af::media {

namespace {

static bool fileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static std::wstring findBinary(const wchar_t* exeName) {
    wchar_t modPath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, modPath, MAX_PATH);
    fs::path exeDir = fs::path(modPath).parent_path();
    fs::path local = exeDir / exeName;
    if (fileExists(local.wstring())) return local.wstring();

    wchar_t found[MAX_PATH]{};
    if (SearchPathW(nullptr, exeName, nullptr, MAX_PATH, found, nullptr) > 0) {
        return std::wstring(found);
    }

    wchar_t localApp[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localApp))) {
        fs::path wgRoot = fs::path(localApp) / L"Microsoft" / L"WinGet" / L"Packages";
        std::error_code ec;
        if (fs::exists(wgRoot, ec)) {
            for (const auto& entry : fs::directory_iterator(wgRoot, ec)) {
                auto name = entry.path().filename().wstring();
                if (name.find(L"FFmpeg") != std::wstring::npos || name.find(L"ffmpeg") != std::wstring::npos) {
                    for (const auto& sub : fs::recursive_directory_iterator(entry.path(), ec)) {
                        if (sub.is_regular_file(ec) && _wcsicmp(sub.path().filename().c_str(), exeName) == 0) {
                            return sub.path().wstring();
                        }
                    }
                }
            }
        }
    }

    wchar_t userProf[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, 0, userProf))) {
        fs::path scoop = fs::path(userProf) / L"scoop" / L"apps" / L"ffmpeg" / L"current" / L"bin" / exeName;
        if (fileExists(scoop.wstring())) return scoop.wstring();
    }

    const wchar_t* fallbacks[] = {
        L"C:\\ffmpeg\\bin",
        L"C:\\Program Files\\ffmpeg\\bin",
        L"C:\\ProgramData\\chocolatey\\bin"
    };
    for (const auto* dir : fallbacks) {
        fs::path p = fs::path(dir) / exeName;
        if (fileExists(p.wstring())) return p.wstring();
    }
    return {};
}

static std::string readPipeAll(HANDLE hRead) {
    std::string out;
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(hRead, buf, sizeof(buf), &n, nullptr) && n > 0) {
        out.append(buf, n);
    }
    return out;
}

static bool runCaptureStdout(const std::wstring& cmdLine, std::string& outStdout, int timeoutMs = 15000) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rPipe = nullptr, wPipe = nullptr;
    if (!CreatePipe(&rPipe, &wPipe, &sa, 0)) return false;
    SetHandleInformation(rPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wPipe;
    si.hStdError = wPipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::vector<wchar_t> cmd(cmdLine.begin(), cmdLine.end());
    cmd.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wPipe);
    if (!ok) {
        CloseHandle(rPipe);
        return false;
    }

    outStdout = readPipeAll(rPipe);
    CloseHandle(rPipe);
    WaitForSingleObject(pi.hProcess, static_cast<DWORD>(timeoutMs));
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

static bool runRawBinaryStdout(const std::wstring& cmdLine, size_t expectedBytes, std::vector<uint8_t>& outBuf) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rPipe = nullptr, wPipe = nullptr;
    if (!CreatePipe(&rPipe, &wPipe, &sa, 0)) return false;
    SetHandleInformation(rPipe, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wPipe;
    si.hStdError = hNul ? hNul : wPipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::vector<wchar_t> cmd(cmdLine.begin(), cmdLine.end());
    cmd.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wPipe);
    if (hNul) CloseHandle(hNul);
    if (!ok) {
        CloseHandle(rPipe);
        return false;
    }

    outBuf.clear();
    outBuf.reserve(expectedBytes);
    uint8_t tmp[65536];
    DWORD n = 0;
    while (ReadFile(rPipe, tmp, sizeof(tmp), &n, nullptr) && n > 0) {
        outBuf.insert(outBuf.end(), tmp, tmp + n);
        if (outBuf.size() >= expectedBytes) break;
    }
    CloseHandle(rPipe);
    WaitForSingleObject(pi.hProcess, 8000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (outBuf.size() < expectedBytes) return false;
    outBuf.resize(expectedBytes);
    return true;
}

static std::wstring buildScaleFilter(int w, int h, bool fillFrame, const wchar_t* flags = L"area") {
    wchar_t buf[320];
    if (fillFrame) {
        swprintf_s(buf, L"scale=%d:%d:force_original_aspect_ratio=increase:flags=%s,crop=%d:%d,setsar=1", w, h, flags, w, h);
    } else {
        swprintf_s(buf, L"scale=%d:%d:force_original_aspect_ratio=decrease:flags=%s,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=black,setsar=1", w, h, flags, w, h);
    }
    return buf;
}

static std::wstring q(const std::wstring& s) {
    return L"\"" + s + L"\"";
}

} // namespace

FfmpegPaths findFfmpeg() {
    FfmpegPaths fp;
    fp.ffmpegExe = findBinary(L"ffmpeg.exe");
    fp.ffprobeExe = findBinary(L"ffprobe.exe");
    fp.valid = !fp.ffmpegExe.empty();
    if (fp.ffprobeExe.empty() && !fp.ffmpegExe.empty()) {
        fs::path beside = fs::path(fp.ffmpegExe).parent_path() / L"ffprobe.exe";
        if (fileExists(beside.wstring())) fp.ffprobeExe = beside.wstring();
    }
    return fp;
}

MediaInfo probeMedia(const FfmpegPaths& ff, const std::wstring& inputPath) {
    MediaInfo mi;
    if (!ff.valid || !fileExists(inputPath)) return mi;
    if (ff.ffprobeExe.empty()) return mi;

    std::wstring cmd = q(ff.ffprobeExe) + L" -v error -show_entries format=duration:stream=codec_type,codec_name,width,height,r_frame_rate,nb_frames -of default=noprint_wrappers=1 " + q(inputPath);
    std::string out;
    if (!runCaptureStdout(cmd, out, 10000)) return mi;

    std::istringstream ss(out);
    std::string line;
    bool inVideo = false;
    while (std::getline(ss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        if (k == "codec_type") {
            inVideo = (v == "video");
            if (v == "audio") mi.hasAudio = true;
        } else if (k == "duration") {
            try { mi.durationSec = std::max(0.0, std::stod(v)); } catch (...) {}
        } else if (inVideo) {
            if (k == "width") { try { mi.width = std::stoi(v); } catch (...) {} }
            else if (k == "height") { try { mi.height = std::stoi(v); } catch (...) {} }
            else if (k == "codec_name") { mi.codec = v; }
            else if (k == "nb_frames" && v != "N/A") { try { mi.estimatedFrames = std::stoi(v); } catch (...) {} }
            else if (k == "r_frame_rate") {
                size_t sl = v.find('/');
                try {
                    if (sl != std::string::npos) {
                        double num = std::stod(v.substr(0, sl));
                        double den = std::stod(v.substr(sl + 1));
                        if (den > 0.0) mi.fps = num / den;
                    } else {
                        mi.fps = std::stod(v);
                    }
                } catch (...) {}
            }
        }
    }
    if (mi.fps <= 0.1 || mi.fps > 240.0) mi.fps = 30.0;
    if (mi.estimatedFrames <= 0 && mi.durationSec > 0.0) {
        mi.estimatedFrames = std::max(1, static_cast<int>(std::round(mi.durationSec * mi.fps)));
    }
    mi.valid = (mi.width > 0 && mi.height > 0);
    return mi;
}

bool extractRgbFrame(const FfmpegPaths& ff, const std::wstring& inputPath, double timeSec,
                     int w, int h, bool fillFrame, std::vector<uint8_t>& outRgb) {
    if (!ff.valid || w <= 0 || h <= 0) return false;
    wchar_t tbuf[64];
    swprintf_s(tbuf, L"%.3f", std::max(0.0, timeSec));

    std::wstring vf = buildScaleFilter(w, h, fillFrame, L"bilinear");
    std::wstring cmd = q(ff.ffmpegExe) + L" -nostats -loglevel error -ss " + tbuf + L" -i " + q(inputPath) +
                       L" -frames:v 1 -vf " + q(vf) + L" -f rawvideo -pix_fmt rgb24 pipe:1";
    size_t need = static_cast<size_t>(w) * static_cast<size_t>(h) * 3;
    return runRawBinaryStdout(cmd, need, outRgb);
}

bool extractPreviewStrip(const FfmpegPaths& ff, const std::wstring& inputPath, double durationSec,
                         int w, int h, bool fillFrame, int maxFrames,
                         std::vector<std::vector<uint8_t>>& outFrames, std::atomic<bool>* cancelFlag) {
    outFrames.clear();
    if (!ff.valid || w <= 0 || h <= 0 || maxFrames <= 0) return false;

    double dur = std::max(0.5, durationSec);
    double sampleFps = std::clamp(static_cast<double>(maxFrames) / dur, 0.08, 30.0);
    wchar_t fpsBuf[32];
    swprintf_s(fpsBuf, L"%.4f", sampleFps);

    std::wstring vf = L"fps=" + std::wstring(fpsBuf) + L"," + buildScaleFilter(w, h, fillFrame, L"bilinear");
    std::wstring cmd = q(ff.ffmpegExe) + L" -nostats -loglevel error -i " + q(inputPath) +
                       L" -vf " + q(vf) + L" -frames:v " + std::to_wstring(maxFrames) +
                       L" -f rawvideo -pix_fmt rgb24 pipe:1";

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rPipe = nullptr, wPipe = nullptr;
    if (!CreatePipe(&rPipe, &wPipe, &sa, 1 << 20)) return false;
    SetHandleInformation(rPipe, HANDLE_FLAG_INHERIT, 0);
    HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wPipe;
    si.hStdError = hNul ? hNul : wPipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::vector<wchar_t> c(cmd.begin(), cmd.end());
    c.push_back(L'\0');
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wPipe);
    if (hNul) CloseHandle(hNul);
    if (!ok) {
        CloseHandle(rPipe);
        return false;
    }

    const size_t frameBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 3;
    std::vector<uint8_t> cur(frameBytes);
    size_t got = 0;
    uint8_t tmp[65536];
    DWORD n = 0;
    while (!(cancelFlag && cancelFlag->load())) {
        if (!ReadFile(rPipe, tmp, sizeof(tmp), &n, nullptr) || n == 0) break;
        size_t off = 0;
        while (off < n) {
            size_t take = std::min(static_cast<size_t>(n) - off, frameBytes - got);
            std::memcpy(cur.data() + got, tmp + off, take);
            got += take;
            off += take;
            if (got == frameBytes) {
                outFrames.push_back(cur);
                got = 0;
                if (static_cast<int>(outFrames.size()) >= maxFrames) break;
            }
        }
        if (static_cast<int>(outFrames.size()) >= maxFrames) break;
    }

    CloseHandle(rPipe);
    if (WaitForSingleObject(pi.hProcess, 2000) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 1000);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return !outFrames.empty();
}

bool saveRgbAsJpeg(const FfmpegPaths& ff, const uint8_t* rgb, int w, int h, const std::wstring& outJpgPath) {
    if (!ff.valid || !rgb || w <= 0 || h <= 0) return false;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rPipe = nullptr, wPipe = nullptr;
    if (!CreatePipe(&rPipe, &wPipe, &sa, 0)) return false;
    SetHandleInformation(wPipe, HANDLE_FLAG_INHERIT, 0);
    HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    wchar_t szBuf[64];
    swprintf_s(szBuf, L"%dx%d", w, h);
    std::wstring cmd = q(ff.ffmpegExe) + L" -y -nostats -loglevel error -f rawvideo -pixel_format rgb24 -video_size " + szBuf +
                       L" -i pipe:0 -frames:v 1 -vf \"scale=960:-1\" -q:v 3 " + q(outJpgPath);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = rPipe;
    si.hStdOutput = hNul ? hNul : rPipe;
    si.hStdError = hNul ? hNul : rPipe;

    std::vector<wchar_t> c(cmd.begin(), cmd.end());
    c.push_back(L'\0');
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(rPipe);
    if (hNul) CloseHandle(hNul);
    if (!ok) {
        CloseHandle(wPipe);
        return false;
    }

    size_t total = static_cast<size_t>(w) * static_cast<size_t>(h) * 3;
    size_t off = 0;
    while (off < total) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(65536, total - off));
        DWORD wr = 0;
        if (!WriteFile(wPipe, rgb + off, chunk, &wr, nullptr) || wr == 0) break;
        off += wr;
    }
    CloseHandle(wPipe);
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0 && fileExists(outJpgPath);
}

DecodeStream::~DecodeStream() { close(); }

bool DecodeStream::open(const FfmpegPaths& ff, const std::wstring& inputPath,
                        int cols, int rows, double outFps, bool fillFrame) {
    close();
    if (!ff.valid || cols <= 0 || rows <= 0) return false;

    frameBytes_ = static_cast<size_t>(cols) * static_cast<size_t>(rows) * 3;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rPipe = nullptr, wPipe = nullptr;
    if (!CreatePipe(&rPipe, &wPipe, &sa, 1 << 20)) return false;
    SetHandleInformation(rPipe, HANDLE_FLAG_INHERIT, 0);
    HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    wchar_t fpsBuf[32];
    swprintf_s(fpsBuf, L"%.3f", outFps > 0.1 ? outFps : 30.0);
    std::wstring vf = buildScaleFilter(cols, rows, fillFrame, L"area") + L",fps=" + fpsBuf;
    std::wstring cmd = q(ff.ffmpegExe) + L" -nostats -loglevel error -i " + q(inputPath) +
                       L" -vf " + q(vf) + L" -f rawvideo -pix_fmt rgb24 pipe:1";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wPipe;
    si.hStdError = hNul ? hNul : wPipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::vector<wchar_t> c(cmd.begin(), cmd.end());
    c.push_back(L'\0');
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wPipe);
    if (hNul) CloseHandle(hNul);
    if (!ok) {
        CloseHandle(rPipe);
        return false;
    }

    CloseHandle(pi.hThread);
    hProc_ = pi.hProcess;
    hPipeRead_ = rPipe;
    return true;
}

bool DecodeStream::readFrame(std::vector<uint8_t>& rgbFrame) {
    if (!hPipeRead_ || frameBytes_ == 0) return false;
    rgbFrame.resize(frameBytes_);
    size_t got = 0;
    while (got < frameBytes_) {
        DWORD n = 0;
        if (!ReadFile(hPipeRead_, rgbFrame.data() + got, static_cast<DWORD>(frameBytes_ - got), &n, nullptr) || n == 0) {
            return false;
        }
        got += n;
    }
    return true;
}

void DecodeStream::close() {
    if (hPipeRead_) {
        CloseHandle(hPipeRead_);
        hPipeRead_ = nullptr;
    }
    if (hProc_) {
        if (WaitForSingleObject(hProc_, 500) == WAIT_TIMEOUT) {
            TerminateProcess(hProc_, 0);
            WaitForSingleObject(hProc_, 1000);
        }
        CloseHandle(hProc_);
        hProc_ = nullptr;
    }
}

EncodeStream::~EncodeStream() { abort(); }

void EncodeStream::stopErrThread() {
    if (errThread_.joinable()) errThread_.join();
    if (hErrRead_) {
        CloseHandle(hErrRead_);
        hErrRead_ = nullptr;
    }
}

bool EncodeStream::open(const FfmpegPaths& ff, const std::wstring& outMp4Path,
                        const std::wstring& audioSourcePath, bool keepAudio,
                        int width, int height, double fps, int crf) {
    abort();
    width = (width + 1) & ~1;
    height = (height + 1) & ~1;
    if (!ff.valid || width <= 0 || height <= 0) return false;

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE inR = nullptr, inW = nullptr;
    HANDLE errR = nullptr, errW = nullptr;
    if (!CreatePipe(&inR, &inW, &sa, 1 << 22)) return false;
    SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    if (!CreatePipe(&errR, &errW, &sa, 65536)) {
        CloseHandle(inR); CloseHandle(inW);
        return false;
    }
    SetHandleInformation(errR, HANDLE_FLAG_INHERIT, 0);

    wchar_t szBuf[64], fpsBuf[32], crfBuf[16];
    swprintf_s(szBuf, L"%dx%d", width, height);
    swprintf_s(fpsBuf, L"%.3f", fps > 0.1 ? fps : 30.0);
    swprintf_s(crfBuf, L"%d", std::clamp(crf, 12, 28));

    std::wstring cmd = q(ff.ffmpegExe) +
        L" -y -nostats -loglevel error -f rawvideo -pixel_format rgb24 -video_size " + szBuf +
        L" -framerate " + fpsBuf + L" -i pipe:0 ";
    if (keepAudio && !audioSourcePath.empty()) {
        cmd += L"-i " + q(audioSourcePath) + L" -map 0:v:0 -map 1:a:0? -c:a aac -b:a 192k -shortest ";
    }
    cmd += L"-c:v libx264 -preset fast -crf " + std::wstring(crfBuf) +
           L" -pix_fmt yuv420p -movflags +faststart " + q(outMp4Path);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = inR;
    si.hStdOutput = errW;
    si.hStdError = errW;

    std::vector<wchar_t> c(cmd.begin(), cmd.end());
    c.push_back(L'\0');
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(inR);
    CloseHandle(errW);
    if (!ok) {
        CloseHandle(inW);
        CloseHandle(errR);
        return false;
    }

    CloseHandle(pi.hThread);
    hProc_ = pi.hProcess;
    hPipeWrite_ = inW;
    hErrRead_ = errR;

    {
        std::lock_guard<std::mutex> lk(errMu_);
        errLog_.clear();
    }
    // Continuously drain stderr pipe in background so FFmpeg never blocks on 4KB/64KB pipe fill!
    errThread_ = std::thread([this, errR]() {
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(errR, buf, sizeof(buf), &n, nullptr) && n > 0) {
            std::lock_guard<std::mutex> lk(errMu_);
            if (errLog_.size() < 16384) errLog_.append(buf, n);
        }
    });
    return true;
}

bool EncodeStream::writeFrame(const uint8_t* rgb, size_t bytes) {
    if (!hPipeWrite_ || !rgb) return false;
    size_t off = 0;
    while (off < bytes) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(131072, bytes - off));
        DWORD wr = 0;
        if (!WriteFile(hPipeWrite_, rgb + off, chunk, &wr, nullptr) || wr == 0) {
            return false;
        }
        off += wr;
    }
    return true;
}

bool EncodeStream::finish(std::string* outError) {
    if (hPipeWrite_) {
        CloseHandle(hPipeWrite_);
        hPipeWrite_ = nullptr;
    }
    if (hProc_) {
        // Wait generously for -movflags +faststart to relocate moov atom cleanly
        WaitForSingleObject(hProc_, 180000);
    }
    stopErrThread();
    if (!hProc_) return false;
    DWORD code = 1;
    GetExitCodeProcess(hProc_, &code);
    CloseHandle(hProc_);
    hProc_ = nullptr;
    if (outError) {
        std::lock_guard<std::mutex> lk(errMu_);
        *outError = errLog_;
    }
    return code == 0;
}

void EncodeStream::abort() {
    if (hPipeWrite_) { CloseHandle(hPipeWrite_); hPipeWrite_ = nullptr; }
    if (hProc_) {
        TerminateProcess(hProc_, 1);
        WaitForSingleObject(hProc_, 1500);
        CloseHandle(hProc_);
        hProc_ = nullptr;
    }
    stopErrThread();
}

} // namespace af::media
