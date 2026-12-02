# ============================================================
# stop-all.ps1 · 安全停机（顺序很重要）
#
#   1. 先停 cpolar 通道（它的看护子进程不会随主进程退出）
#   2. 再停审核站守护与服务进程
#
#   错误顺序（先杀服务进程）会留下 cpolar 孤儿进程，
#   之后新起隧道会抢不到端口/资源。
# ============================================================
param([switch]$KeepReviewSite)
$ErrorActionPreference = 'Continue'
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$root = Split-Path $PSScriptRoot -Parent

$cpolarCount = (Get-Process cpolar -ErrorAction SilentlyContinue | Measure-Object).Count
if ($cpolarCount -gt 0) {
    Write-Host ('1) 停止 cpolar 通道（{0} 个进程）…' -f $cpolarCount) -ForegroundColor Cyan
    Get-Process cpolar -ErrorAction SilentlyContinue | ForEach-Object {
        try { $_.Kill() } catch { }
    }
    Start-Sleep -Seconds 2
    $left = (Get-Process cpolar -ErrorAction SilentlyContinue | Measure-Object).Count
    if ($left -gt 0) {
        # 看护进程可能在 SYSTEM 下，需要提权才能清干净
        taskkill /F /IM cpolar.exe /T 2>&1 | Out-Null
        Start-Sleep -Seconds 2
        $left = (Get-Process cpolar -ErrorAction SilentlyContinue | Measure-Object).Count
    }
    if ($left -gt 0) {
        Write-Host ('   ⚠ 仍有 {0} 个进程（多为 SYSTEM 权限），建议重启电脑' -f $left) -ForegroundColor Yellow
    } else {
        Write-Host '   ✓ 通道已全部结束' -ForegroundColor Green
    }
} else {
    Write-Host '1) cpolar 通道：未运行'
}

if (-not $KeepReviewSite) {
    Write-Host '2) 停止审核站守护…' -ForegroundColor Cyan
    $stopReview = Join-Path $root 'scripts\stop-review.ps1'
    if (Test-Path $stopReview) {
        & powershell -NoProfile -ExecutionPolicy Bypass -File $stopReview | Out-Null
        Write-Host '   ✓ 审核站已停止' -ForegroundColor Green
    }
}

Write-Host '3) 停止服务进程…' -ForegroundColor Cyan
Get-Process attendance_server -ErrorAction SilentlyContinue | ForEach-Object {
    try { $_.Kill() } catch { }
}
Start-Sleep -Seconds 1
$leftServer = (Get-Process attendance_server -ErrorAction SilentlyContinue | Measure-Object).Count
Write-Host ($(if ($leftServer -eq 0) { '   ✓ 服务已停止' } else { '   ⚠ 仍有服务进程' }))
Write-Host ''
Write-Host '停机完成。' -ForegroundColor Green
