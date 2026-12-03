# 一键构建联网版后端（Qt6 + CMake + Ninja + MSVC）
# 用法:  powershell -ExecutionPolicy Bypass -File build.ps1
#        powershell -ExecutionPolicy Bypass -File build.ps1 -Clean -BuildDir build
#        powershell -ExecutionPolicy Bypass -File build.ps1 -QtDir "D:\AAA_Software\Qt6\6.12.0\msvc2022_64"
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

# 编码检查：含中文的 .ps1/.bat 必须带 UTF-8 BOM。
# 没有 BOM 时 Windows PowerShell 5.1 会按 GBK 解码 → 中文乱码、甚至整段语法错误
# （启动.bat / start.ps1 已经被这个坑坑过两次）。检查不过直接失败，别把坏脚本发出去。
$encodingCheck = Join-Path $root 'scripts\check-encoding.ps1'
if (Test-Path $encodingCheck) {
    & $encodingCheck
    if ($LASTEXITCODE -ne 0) {
        throw '脚本编码检查未通过（见上）。修复：powershell -ExecutionPolicy Bypass -File scripts\check-encoding.ps1 -Fix'
    }
}

function Test-QtDir([string]$dir) {
    if (-not $dir) { return $false }
    return (Test-Path (Join-Path $dir 'lib\cmake\Qt6\Qt6Config.cmake'))
}

# ---------- 自动探测 Qt6（不写死安装名，兼容 Qt / Qt6 两种目录） ----------
if (-not (Test-QtDir $QtDir)) {
    $candidates = New-Object System.Collections.Generic.List[string]
    if ($env:CMAKE_PREFIX_PATH) { $candidates.Add($env:CMAKE_PREFIX_PATH) }
    $candidates.Add('D:\AAA_Software\Qt6\6.12.0\msvc2022_64')
    $candidates.Add('D:\AAA_Software\Qt\6.12.0\msvc2022_64')
    foreach ($rootDir in @('D:\AAA_Software', 'C:\Qt')) {
        Get-ChildItem $rootDir -Directory -Filter 'Qt*' -ErrorAction SilentlyContinue | ForEach-Object {
            $qtInstall = $_.FullName
            Get-ChildItem $qtInstall -Directory -ErrorAction SilentlyContinue | ForEach-Object {
                Get-ChildItem $_.FullName -Directory -Filter 'msvc*' -ErrorAction SilentlyContinue | ForEach-Object {
                    $candidates.Add($_.FullName)
                }
            }
        }
    }
    $QtDir = $candidates | Select-Object -Unique | Where-Object { Test-QtDir $_ } | Select-Object -First 1
}
if (-not (Test-QtDir $QtDir)) {
    throw ('找不到 Qt6：' + $QtDir + '。请用 -QtDir 指定 Qt 安装目录（需含 lib\cmake\Qt6\Qt6Config.cmake），或设置 CMAKE_PREFIX_PATH 环境变量。')
}

# ---------- 自动探测 Visual Studio 的 VsDevCmd.bat ----------
if (-not $VsDevCmd) {
    $vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $install = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($install) { $VsDevCmd = Join-Path $install 'Common7\Tools\VsDevCmd.bat' }
    }
}
if (-not $VsDevCmd -or -not (Test-Path $VsDevCmd)) {
    $vcCandidates = @(
        'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat'
    )
    foreach ($base in @('D:\AAA_Software\VS', 'C:\Program Files\Microsoft Visual Studio', 'C:\Program Files (x86)\Microsoft Visual Studio')) {
        Get-ChildItem $base -Directory -ErrorAction SilentlyContinue | ForEach-Object {
            $vcCandidates += (Join-Path $_.FullName 'Common7\Tools\VsDevCmd.bat')
        }
    }
    $VsDevCmd = $vcCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $VsDevCmd) { throw '找不到 Visual Studio 的 VsDevCmd.bat，请用 -VsDevCmd 指定。' }

$buildPath = Join-Path $root $BuildDir
if ($Clean -and (Test-Path $buildPath)) {
    Remove-Item -Recurse -Force $buildPath
}
New-Item -ItemType Directory -Force -Path $buildPath | Out-Null

# Qt 自带 Ninja / CMake 可能不在 PATH：优先使用 Qt 安装目录里的工具
$extraPath = Join-Path $QtDir 'bin'
$qtInstallRoot = Split-Path (Split-Path $QtDir -Parent) -Parent
foreach ($toolDir in @((Join-Path $qtInstallRoot 'Tools\Ninja'), (Join-Path $qtInstallRoot 'Tools\CMake\bin'))) {
    if (Test-Path $toolDir) { $extraPath = $extraPath + ';' + $toolDir }
}

$cmakeArgs = '-S "' + $root + '" -B "' + $buildPath + '" -G Ninja -DCMAKE_BUILD_TYPE=' + $Config + ' -DCMAKE_PREFIX_PATH="' + $QtDir + '"'
$cmdLine = 'set "PATH=' + $extraPath + ';%PATH%" && call "' + $VsDevCmd + '" -arch=x64 -host_arch=x64 >nul 2>&1 && cmake ' + $cmakeArgs + ' && cmake --build "' + $buildPath + '"'
Write-Host '[build] Qt     :' $QtDir
Write-Host '[build] MSVC   :' $VsDevCmd
Write-Host '[build] 构建目录:' $buildPath
cmd /c $cmdLine
if ($LASTEXITCODE -ne 0) { throw ("构建失败（exit $LASTEXITCODE）") }

$exe = Join-Path $buildPath 'attendance_server.exe'
if (-not (Test-Path $exe)) { throw "构建完成但未找到 $exe" }
Write-Host ''
Write-Host '[build] 构建成功：' $exe
Write-Host '[build] 启动服务： powershell -ExecutionPolicy Bypass -File run.ps1'