# ============================================================
# cpolar-tunnel.ps1 · 用 cpolar 默认域名把本地服务暴露到公网
#
#   用途：WPS 表单的数据推送（Webhook）需要一个公网可达的地址。
#   这个脚本起一条 cpolar 隧道，拿到公网 URL，并拼好回调地址。
#
#   用法：
#     powershell -ExecutionPolicy Bypass -File scripts\cpolar-tunnel.ps1
#     ... -Port 80          要暴露的本地端口（默认 80，即审核站）
#     ... -RotateToken      顺便重置 WPS 回调令牌
#     ... -Stop             停掉隧道
# ============================================================
param(
    [int]$Port = 80,
    [string]$CpolarExe = 'D:\AAA_Software\Cpolar\cpolar.exe',
    [string]$Root = '',
    [switch]$RotateToken,
    [switch]$Stop
)
$ErrorActionPreference = 'Stop'
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

if (-not $Root) { $Root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent }
$serverExe = Join-Path $Root 'build\attendance_server.exe'

if ($Stop) {
    Get-Process cpolar -ErrorAction SilentlyContinue | ForEach-Object {
        try { $_.Kill(); Write-Host ('已停止 cpolar PID=' + $_.Id) } catch { }
    }
    exit 0
}

if (-not (Test-Path $CpolarExe)) { throw ('找不到 cpolar：' + $CpolarExe) }

$logDir = Join-Path $Root 'tests\tmp'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
$log = Join-Path $logDir 'cpolar.log'
if (Test-Path $log) { Remove-Item $log -Force }

Write-Host '== 启动 cpolar 隧道 ==' -ForegroundColor Cyan
Get-Process cpolar -ErrorAction SilentlyContinue | ForEach-Object { try { $_.Kill() } catch { } }
Start-Sleep -Seconds 1
$portText = $Port.ToString()
Start-Process -FilePath $CpolarExe -ArgumentList @('http', $portText, '-log=stdout') -RedirectStandardOutput $log -RedirectStandardError ($log + '.err') -WindowStyle Hidden | Out-Null

$publicUrl = ''
for ($i = 0; $i -lt 25; $i++) {
    Start-Sleep -Seconds 2
    if (-not (Test-Path $log)) { continue }
    $text = Get-Content $log -Raw -ErrorAction SilentlyContinue
    $hit = [regex]::Match($text, 'https://[a-z0-9-]+(?:\.r\d+)?\.(?:vip\.)?cpolar\.(?:top|cn|io|com)')
    if ($hit.Success) { $publicUrl = $hit.Value; break }
}
if (-not $publicUrl) {
    Write-Host '没有拿到公网地址，检查日志：' -ForegroundColor Red
    Write-Host ('  ' + $log) -ForegroundColor DarkGray
    if (Test-Path $log) { Get-Content $log | Select-Object -Last 12 }
    exit 1
}

Write-Host ('  公网地址：' + $publicUrl + '  ->  本地 :' + $Port) -ForegroundColor Green

Write-Host '== 读取 WPS 回调令牌 ==' -ForegroundColor Cyan
$callArgs = @('--wps-webhook')
if ($RotateToken) { $callArgs += '--rotate' }
$info = & $serverExe @callArgs 2>&1
$tokenLine = ($info | Where-Object { $_ -match '令牌' } | Select-Object -First 1)
if (-not $tokenLine) {
    Write-Host '  取令牌失败，手动跑 attendance_server.exe --wps-webhook' -ForegroundColor Yellow
    exit 1
}
$token = ($tokenLine -split ':', 2)[1].Trim()

$hookUrl = $publicUrl + '/api/integrations/wps/webhook?token=' + $token
Write-Host ''
Write-Host '================ 填到 WPS 表单里 ================' -ForegroundColor Green
Write-Host ('  回调地址：' + $hookUrl)
Write-Host ''
Write-Host '  路径：WPS 表单 → 设置 → 数据推送 → 粘贴上面的地址' -ForegroundColor Yellow
Write-Host '  注意：' -ForegroundColor DarkGray
Write-Host '    - cpolar 免费版重启后地址会变，变了要回 WPS 改一次' -ForegroundColor DarkGray
Write-Host '    - 想固定地址：用 cpolar 配置里已有的自定义域名 zaixuexidefish.cc' -ForegroundColor DarkGray
Write-Host '==================================================' -ForegroundColor Green
Write-Host ''
Write-Host ('隧道日志：' + $log) -ForegroundColor DarkGray
