param(
    [switch]$TestsOnly,
    [switch]$Release = $true
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $root 'build'
if (!(Test-Path $buildDir)) { New-Item -ItemType Directory -Path $buildDir | Out-Null }

$vcvars = @(
    "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
    "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
    "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
    "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
) | Where-Object { Test-Path $_ } | Select-Object -First 1

if (-not $vcvars) { throw "Could not find Visual Studio 2022 vcvars64.bat" }

$envDump = cmd /c "`"$vcvars`" >nul && set"
foreach ($line in $envDump) {
    if ($line -match '^([^=]+)=(.*)$') {
        [System.Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process')
    }
}

$cflags = @('/std:c++20', '/EHsc', '/utf-8', '/W3', '/MP', '/DUNICODE', '/D_UNICODE', '/DWIN32_LEAN_AND_MEAN', '/DNOMINMAX', '/D_CRT_SECURE_NO_WARNINGS', "/I$root\src", "/I$root\res")
if ($Release) {
    $cflags += @('/O2', '/MT')
} else {
    $cflags += @('/Od', '/Zi', '/MTd')
}

$libs = @(
    'user32.lib', 'gdi32.lib', 'gdiplus.lib', 'dwmapi.lib', 'uxtheme.lib',
    'shell32.lib', 'comctl32.lib', 'comdlg32.lib', 'ole32.lib', 'shlwapi.lib', 'advapi32.lib'
)

Write-Host "[1/3] Compiling resources..." -ForegroundColor Cyan
& rc.exe /nologo /I"$root\res" /fo"$buildDir\app.res" "$root\res\app.rc"
if ($LASTEXITCODE -ne 0) { throw "rc.exe failed" }

$coreSrc = @(
    "$root\src\core\ffmpeg_pipe.cpp",
    "$root\src\core\ascii_renderer.cpp",
    "$root\src\core\we_integration.cpp"
)

$objApp = Join-Path $buildDir 'obj_app'
$objTests = Join-Path $buildDir 'obj_tests'
foreach ($d in @($objApp, $objTests)) {
    if (!(Test-Path $d)) { New-Item -ItemType Directory -Path $d | Out-Null }
}

if (-not $TestsOnly) {
    Write-Host "[2/3] Building AsciiForge.exe..." -ForegroundColor Cyan
    $appSrc = $coreSrc + @(
        "$root\src\ui\studio_window.cpp",
        "$root\src\main.cpp"
    )
    & cl.exe @cflags /nologo /Fo"$objApp\" /Fe"$buildDir\AsciiForge.exe" @appSrc "$buildDir\app.res" /link /SUBSYSTEM:WINDOWS @libs
    if ($LASTEXITCODE -ne 0) { throw "AsciiForge.exe build failed" }
    Write-Host "Built: $buildDir\AsciiForge.exe" -ForegroundColor Green
}

Write-Host "[3/3] Building unit & render tests..." -ForegroundColor Cyan
& cl.exe @cflags /nologo /Fo"$objTests\" /Fe"$buildDir\test_ascii.exe" "$root\tests\test_ascii.cpp" @coreSrc /link /SUBSYSTEM:CONSOLE @libs
if ($LASTEXITCODE -ne 0) { throw "test_ascii.exe build failed" }

Write-Host "Build complete!" -ForegroundColor Green
