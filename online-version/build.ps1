# 一键构建联网版后端（Qt6 + CMake + Ninja + MSVC）
# 用法:  powershell -ExecutionPolicy Bypass -File build.ps1
#        powershell -ExecutionPolicy Bypass -File build.ps1 -Clean -BuildDir build
param(
    [string]$BuildDir = 'build',
    [string]$Config = 'Release',
    [string]$QtDir = $env:CMAKE_PREFIX_PATH,
    [string]$VsDevCmd = '',
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
# Windows PowerShell 5.1 控制台默认 GBK：切到 UTF-8 以正确显示构建日志中的中文
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }
$root = $PSScriptRoot

if (-not $QtDir) {
    $QtDir = 'D:\AAA_Software\Qt\6.12.0\msvc2022_64'
}
if (-not (Test-Path (Join-Path $QtDir 'lib\cmake\Qt6\Qt6Config.cmake'))) {
    throw "找不到 Qt6：$QtDir。请用 -QtDir 指定 Qt 安装目录，或设置 CMAKE_PREFIX_PATH 环境变量。"
}

if (-not $VsDevCmd) {
    $vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $install = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($install) { $VsDevCmd = Join-Path $install 'Common7\Tools\VsDevCmd.bat' }
    }
}
if (-not $VsDevCmd -or -not (Test-Path $VsDevCmd)) {
    $candidates = @(
        'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat'
    )
    $VsDevCmd = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $VsDevCmd) { throw '找不到 Visual Studio 的 VsDevCmd.bat，请用 -VsDevCmd 指定。' }

$buildPath = Join-Path $root $BuildDir
if ($Clean -and (Test-Path $buildPath)) {
    Remove-Item -Recurse -Force $buildPath
}
New-Item -ItemType Directory -Force -Path $buildPath | Out-Null

$cmakeArgs = '-S "' + $root + '" -B "' + $buildPath + '" -G Ninja -DCMAKE_BUILD_TYPE=' + $Config + ' -DCMAKE_PREFIX_PATH="' + $QtDir + '"'
$cmdLine = 'call "' + $VsDevCmd + '" -arch=x64 -host_arch=x64 >nul 2>&1 && cmake ' + $cmakeArgs + ' && cmake --build "' + $buildPath + '"'
Write-Host '[build] Qt     :' $QtDir
Write-Host '[build] MSVC   :' $VsDevCmd
Write-Host '[build] 构建目录:' $buildPath
cmd /c $cmdLine
if ($LASTEXITCODE -ne 0) { throw "构建失败（exit $LASTEXITCODE）" }

$exe = Join-Path $buildPath 'attendance_server.exe'
if (-not (Test-Path $exe)) { throw "构建完成但未找到 $exe" }
Write-Host ''
Write-Host '[build] 构建成功：' $exe
Write-Host '[build] 启动服务： powershell -ExecutionPolicy Bypass -File run.ps1'