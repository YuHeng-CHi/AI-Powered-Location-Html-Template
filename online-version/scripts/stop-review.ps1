# 停止审核站守护与服务（供维护/重新构建时使用）
$ErrorActionPreference = 'Continue'
$name = 'review-site.ps1'
$self = $PID

# 只匹配真正以 -File 方式运行守护脚本的 powershell，排除自己
$targets = Get-CimInstance Win32_Process -Filter "Name='powershell.exe'" | Where-Object {
    $_.ProcessId -ne $self -and $_.CommandLine -and $_.CommandLine.Contains('-File') -and $_.CommandLine.Contains($name)
}
foreach ($t in $targets) {
    try {
        Stop-Process -Id $t.ProcessId -Force -ErrorAction Stop
        Write-Host ('  已停止守护 PID=' + $t.ProcessId)
    } catch {
        Write-Host ('  停止守护失败 PID=' + $t.ProcessId + '：' + $_.Exception.Message)
    }
}
if (-not $targets) { Write-Host '  没有正在运行的守护进程' }

Get-Process attendance_server -ErrorAction SilentlyContinue | ForEach-Object {
    try { $_.Kill(); Write-Host ('  已停止服务 PID=' + $_.Id) } catch {}
}
Start-Sleep -Seconds 2
Write-Host ('  剩余服务进程: ' + ((Get-Process attendance_server -ErrorAction SilentlyContinue | Measure-Object).Count))
