# ============================================================
# review-site-stop.ps1 · 停止审核期常驻服务
#
#   1. 停止计划任务（否则下次登录又会被拉起）；
#   2. 结束正在运行的服务进程。
#
# 审核通过后执行本脚本，然后在桌面控制台把站点模式切回 app，
# 或执行：  .\build\attendance_server.exe --headless --site-mode app
# ============================================================
$ErrorActionPreference = 'Continue'

$taskName = 'ZaiXueXiDeYu-ReviewSite'

try {
    Stop-ScheduledTask -TaskName $taskName -ErrorAction Stop
    Write-Host ('已停止计划任务：' + $taskName) -ForegroundColor Yellow
} catch {
    Write-Host ('计划任务未在运行或不存在：' + $taskName) -ForegroundColor DarkGray
}

Get-Process attendance_server -ErrorAction SilentlyContinue | ForEach-Object {
    try {
        $_.Kill()
        Write-Host ('已结束进程 PID=' + $_.Id) -ForegroundColor Yellow
    } catch {
        Write-Host ('结束进程失败 PID=' + $_.Id + '：' + $_.Exception.Message) -ForegroundColor Red
    }
}

Write-Host ''
Write-Host '提示：计划任务仍会在下次登录时自动启动。' -ForegroundColor DarkGray
Write-Host ('      要彻底注销请执行： Unregister-ScheduledTask -TaskName ' + $taskName + ' -Confirm:$false') -ForegroundColor DarkGray
