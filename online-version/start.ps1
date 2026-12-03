# ============================================================
# start.ps1 · 一键启动（正式发布版）
#
#   双击「启动.bat」或执行：
#     powershell -ExecutionPolicy Bypass -File start.ps1
#
#   默认打开桌面控制台（可视化数据库 / 日志 / 一键启动服务）；
#   加 -Headless 则以纯后端方式运行，适合服务器部署。
#
#   参数：
#     -Headless      无界面模式
#     -Port 8080     覆盖监听端口
#     -HostAddress   覆盖监听地址（默认取 data/config.json）
#     -NoBuild       跳过缺失时的自动构建
#     -QtDir         指定 Qt6 安装目录（自动探测失败时使用）
# ============================================================
param(
    [switch]$Headless,
    [int]$Port = 0,
    [string]$HostAddress = '',
    [string]$Db = '',
    [switch]$NoBuild,
    [string]$QtDir = $env:CMAKE_PREFIX_PATH,
    [switch]$KeepConsole
)
$ErrorActionPreference = 'Stop'
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }
$root = $PSScriptRoot
$exe = Join-Path $root 'build\attendance_server.exe'

$repoRoot = Split-Path $root -Parent
$launcher = Split-Path $PSCommandPath -Leaf
$isDoubleClick = ($launcher -eq 'start.ps1')

if (-not (Test-Path $exe)) {
    if ($NoBuild) { throw ('未找到可执行文件，请先运行 build.ps1：' + $exe) }
    Write-Host '[start] 首次运行，正在构建服务端…' -ForegroundColor Cyan
    $buildArgs = @{ BuildDir = 'build' }
    if ($QtDir) { $buildArgs['QtDir'] = $QtDir }
    & (Join-Path $root 'build.ps1') @buildArgs
    if (-not (Test-Path $exe)) { throw '构建失败，请查看上方日志' }
}

# Qt6 运行库目录（避免缺少 DLL）
$qtCandidates = @($QtDir, 'D:\AAA_Software\Qt6\6.12.0\msvc2022_64', 'D:\AAA_Software\Qt\6.12.0\msvc2022_64')
foreach ($candidate in $qtCandidates) {
    if ($candidate -and (Test-Path (Join-Path $candidate 'bin\Qt6Core.dll'))) {
        $env:PATH = (Join-Path $candidate 'bin') + ';' + $env:PATH
        break
    }
}

$argList = @()
if ($Headless) { $argList += '--headless' }
if ($Port -gt 0) { $argList += @('--port', "$Port") }
if ($HostAddress) { $argList += @('--host', $HostAddress) }
if ($Db) { $argList += @('--db', $Db) }
# GUI 模式默认把控制台藏掉（双击直接看不到黑框）；只有 /调试.bat 才要它
if (-not $Headless) {
    if ($KeepConsole) { $argList += '--keep-console' } else { $argList += '--hide-console' }
}

Write-Host ''
if ($Headless) {
    Write-Host '  以无界面模式启动服务（Ctrl+C 停止）' -ForegroundColor Cyan
    & $exe @argList
} else {
    Write-Host '  正在打开桌面控制台…' -ForegroundColor Cyan
    Write-Host '  · 控制台里点「一键启动服务」开始对外提供访问'
    Write-Host '  · 日志、数据库、学生/场次/考勤/用户管理都在控制台里'
    Write-Host ''
    # 控制台窗口直接隐藏，只保留图形界面（要看控制台输出请用 启动-调试.bat）。
    # 注意：Windows PowerShell 5.1 不接受空的 -ArgumentList，无参数时必须省略该参数。
    $startParams = @{ FilePath = $exe; WindowStyle = 'Hidden' }
    $argLine = ($argList -join ' ').Trim()
    if ($argLine) { $startParams['ArgumentList'] = $argLine }
    Start-Process @startParams
}

# 只有「调试：保留控制台」时才停一下让用户看输出；
# 正常启动时窗口要尽快消失（.bat 的窗口停留时间就是这个脚本的执行时间）。
if ($KeepConsole) {
    Start-Sleep -Seconds 2
}