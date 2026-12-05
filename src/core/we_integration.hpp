#pragma once
#include "core/types.hpp"
#include <string>

namespace af::we {

WeInfo detectWallpaperEngine(const std::wstring& customInstallDir = {});
std::wstring sanitizeFolderName(const std::wstring& title);
std::wstring createTempStageDir();
void removeDirQuietly(const std::wstring& dir);
bool commitProjectAtomically(const std::wstring& stageDir,
                             const std::wstring& targetParentDir,
                             const std::wstring& title,
                             const std::wstring& sourceFileName,
                             std::wstring& outProjectDir,
                             std::wstring& outMp4Path);
bool writeVideoProjectJson(const std::wstring& projectDir, const std::wstring& title, const std::wstring& sourceFileName);
bool applyWallpaper(const WeInfo& we, const std::wstring& mp4OrProjectPath, bool allMonitors = true);
int monitorCount();

} // namespace af::we
