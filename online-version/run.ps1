# ============================================================
# run.ps1 · 兼容入口（等价于 start.ps1）
#
#   默认以「无界面模式」在控制台前台运行服务；加 -Gui 则打开桌面控制台。
#   一次性部署请优先用 start.ps1（或双击 启动.bat / 启动-无界面.bat）。
#
#   示例：
#     powershell -ExecutionPolicy Bypass -File run.ps1 -Port 8080
#     powershell -ExecutionPolicy Bypass -File run.ps1 -Gui
#     powershell -ExecutionPolicy Bypass -File run.ps1 -Db D:\data\attendance.db -NoBuild
# ============================================================
param(
    [string]$HostAddress = '',
    [int]$Port = 0,
    [string]$Db = '',
    [switch]$Gui,
    [switch]$NoBuild,
    [string]$QtDir = $env:CMAKE_PREFIX_PATH
)
$ErrorActionPreference = 'Stop'
$argsToStart = @{ NoBuild = [bool]$NoBuild }
if ($QtDir) { $argsToStart['QtDir'] = $QtDir }
if ($Port -gt 0) { $argsToStart['Port'] = $Port }
if ($HostAddress) { $argsToStart['HostAddress'] = $HostAddress }
if ($Db) { $argsToStart['Db'] = $Db }
if (-not $Gui) { $argsToStart['Headless'] = $true }
& (Join-Path $PSScriptRoot 'start.ps1') @argsToStart
