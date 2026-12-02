# ============================================================
# install-review-task.ps1 · 让「在学习的鱼」审核站开机常驻
#
#   .\scripts\install-review-task.ps1            安装并立即启动
#   .\scripts\install-review-task.ps1 -Uninstall 卸载
#
# 两条路线，自动选择：
#   1. 计划任务（最干净，但需要管理员权限）；
#   2. 启动文件夹 + VBS 静默启动（不需要管理员，登录后自动拉起）。
# 本机策略拒绝了计划任务，所以实际走的是第 2 条。
#
# 真正保活靠 scripts\review-site.ps1 的守护循环：
# 进程崩了会被自动重启，已在跑则不重复启动。
# ============================================================
param(
    [switch]$Uninstall
)
$ErrorActionPreference = 'Stop'

$taskName = 'ZaiXueXiDeYu-ReviewSite'
$root = Split-Path $PSScriptRoot -Parent
$runner = Join-Path $root 'scripts\review-site.ps1'
$startupDir = [Environment]::GetFolderPath('Startup')
$startupLink = Join-Path $startupDir 'ZaiXueXiDeYu-ReviewSite.vbs'

if ($Uninstall) {
    if (Test-Path $startupLink) {
        Remove-Item $startupLink -Force
        Write-Host ('已移除启动项：' + $startupLink) -ForegroundColor Yellow
    } else {
        Write-Host '启动项不存在（可能已移除）' -ForegroundColor DarkGray
    }
    try {
        if (Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue) {
            Unregister-ScheduledTask -TaskName $taskName -Confirm:$false
            Write-Host ('已移除计划任务：' + $taskName) -ForegroundColor Yellow
        }
    } catch { }
    exit 0
}

if (-not (Test-Path $runner)) { throw ('找不到守护脚本：' + $runner) }

# ---------- 路线 1：计划任务 ----------
$installed = $false
try {
    $action = New-ScheduledTaskAction -Execute 'powershell.exe' `
        -Argument ('-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File "' + $runner + '"')
    $trigger = New-ScheduledTaskTrigger -AtLogOn
    $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
        -StartWhenAvailable -ExecutionTimeLimit ([TimeSpan]::Zero)
    Register-ScheduledTask -TaskName $taskName -Action $action -Trigger $trigger -Settings $settings `
        -Description '审核期常驻：在学习的鱼个人空间（review 模式）' -Force | Out-Null
    Start-ScheduledTask -TaskName $taskName
    Write-Host ('[计划任务] 已注册并启动：' + $taskName) -ForegroundColor Green
    $installed = $true
} catch {
    Write-Host '[计划任务] 无权限，改用启动文件夹方案' -ForegroundColor Yellow
}

# ---------- 路线 2：启动文件夹 + VBS ----------
if (-not $installed) {
    # VBS 里嵌引号要用两个双引号（""），不能用反斜杠转义。
    # 这里在 PowerShell 里用单引号字符串拼接，避免二次转义。
    $vbsLine = 'sh.Run "powershell.exe -NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File ""' + $runner + '""", 0, False'
    $vbsLines = @('Set sh = CreateObject("WScript.Shell")', $vbsLine)
    $vbs = [string]::Join([Environment]::NewLine, $vbsLines)
    New-Item -ItemType Directory -Force -Path $startupDir | Out-Null
    Set-Content -Path $startupLink -Value $vbs -Encoding ASCII
    Write-Host ('[启动文件夹] 已写入：' + $startupLink) -ForegroundColor Green
    Start-Process -FilePath 'wscript.exe' -ArgumentList ('"' + $startupLink + '"') -WindowStyle Hidden
    Write-Host '已立即启动（守护进程在后台，无窗口）' -ForegroundColor Green
}
Start-Sleep -Seconds 8
$p = Get-Process attendance_server -ErrorAction SilentlyContinue
if ($p) {
    Write-Host ('服务进程 PID=' + (($p | Select-Object -ExpandProperty Id) -join ',')) -ForegroundColor Green
} else {
    Write-Host '服务进程尚未出现，请查看 logs/review-site.log' -ForegroundColor Yellow
}
