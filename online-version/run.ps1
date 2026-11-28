# 启动联网版后端服务
# 用法:  powershell -ExecutionPolicy Bypass -File run.ps1 -Port 8080
param(
    [string]$HostAddress = '0.0.0.0',
    [int]$Port = 8080,
    [string]$BuildDir = 'build',
    [string]$Db = '',
    [string]$QtDir = $env:CMAKE_PREFIX_PATH,
    [switch]$NoBuild
)
$ErrorActionPreference = 'Stop'
# Windows PowerShell 5.1 控制台默认 GBK：切到 UTF-8 以正确显示服务端中文日志
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8; $OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }
$root = $PSScriptRoot
if (-not $QtDir) { $QtDir = 'D:\AAA_Software\Qt\6.12.0\msvc2022_64' }
$exe = Join-Path $root (Join-Path $BuildDir 'attendance_server.exe')

if (-not (Test-Path $exe)) {
    if ($NoBuild) { throw "未找到 $exe，请先运行 build.ps1" }
    Write-Host '[run] 未找到可执行文件，先执行构建…'
    & (Join-Path $root 'build.ps1') -BuildDir $BuildDir -QtDir $QtDir
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $exe)) { throw '构建失败' }
}

$qtBin = Join-Path $QtDir 'bin'
$env:PATH = $qtBin + ';' + $env:PATH

$argsList = @('--host', $HostAddress, '--port', "$Port")
if ($Db) { $argsList += @('--db', $Db) }
Write-Host "[run] $exe $($argsList -join ' ')"
Write-Host "[run] 浏览器打开 http://127.0.0.1:$Port/"
Write-Host '[run] 演示账号：teacher、admin（默认密码见 README，首次部署请立即修改）'
Write-Host '[run] Ctrl+C 停止服务'
& $exe @argsList