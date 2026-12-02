# ============================================================
# review-site.ps1 · 审核期常驻守护
#
# 作用：让「在学习的鱼」个人空间一直在线，直到审核结束。
#   - 进程退出（崩溃、被杀）后自动拉起；
#   - 已经在跑就不重复启动，不会出现两个实例抢端口；
#   - 每次启停都写 logs/review-site.log，出问题有据可查。
#
# 由计划任务 ZaiXueXiDeYu-ReviewSite 在登录时自动调用；
# 也可以手工运行（前台窗口，关掉窗口即停止守护）。
# ============================================================
param(
    [int]$Port = 80,
    [switch]$Once   # 只启动一次不守护（调试用）
)
$ErrorActionPreference = 'Stop'

$root = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $root 'build\attendance_server.exe'
$logDir = Join-Path $root 'logs'
$logFile = Join-Path $logDir 'review-site.log'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null

# 运行库路径：计划任务启动时 PATH 里没有 Qt，必须自己补上
$qtCandidates = @(
    'D:\AAA_Software\Qt6\6.12.0\msvc2022_64\bin',
    $env:CMAKE_PREFIX_PATH
)
foreach ($qt in $qtCandidates) {
    if ($qt -and (Test-Path (Join-Path $qt 'Qt6Core.dll'))) {
        $env:PATH = $qt + ';' + $env:PATH
        break
    }
}

function Write-Log([string]$message) {
    $line = '[' + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss') + '] ' + $message
    Add-Content -Path $logFile -Value $line -Encoding UTF8
}

if (-not (Test-Path $exe)) {
    Write-Log ('找不到可执行文件，请先构建：' + $exe)
    exit 1
}

# 端口与模式在这里钉死：控制台把 config.json 改成「本地测试」也不影响审核站
# 地址/端口/模式全部钉死：控制台把 config.json 改成「本地测试 127.0.0.1:8080」
# 也不会让审核站缩回回环地址或换端口
$exeArgs = @('--headless', '--host', '0.0.0.0', '--port', [string]$Port, '--site-mode', 'review')

Set-Content -Path (Join-Path $logDir 'review-site.pid') -Value $PID -Encoding ASCII
Write-Log ('守护启动（审核模式常驻），PID=' + $PID)

while ($true) {
    $已有的 = Get-Process attendance_server -ErrorAction SilentlyContinue
    if ($已有的) {
        Start-Sleep -Seconds 10
        if ($Once) { break }
        continue
    }

    $startedAt = Get-Date
    Write-Log ('启动服务 ' + ($exeArgs -join ' '))
    try {
        $proc = Start-Process -FilePath $exe -ArgumentList $exeArgs -WorkingDirectory $root -PassThru -WindowStyle Hidden
    } catch {
        Write-Log ('启动失败：' + $_.Exception.Message + '，30 秒后重试')
        Start-Sleep -Seconds 30
        if ($Once) { break }
        continue
    }

    if ($Once) {
        Start-Sleep -Seconds 3
        Write-Log ('一次性启动完成，PID=' + $proc.Id)
        break
    }

    $proc.WaitForExit()
    $seconds = [int]((Get-Date) - $startedAt).TotalSeconds
    Write-Log ('进程退出 code=' + $proc.ExitCode + ' 存活 ' + $seconds + ' 秒')

    # 起来就挂（比如端口被占）→ 退避，避免疯狂重启刷日志
    if ($seconds -lt 30) { Start-Sleep -Seconds 20 } else { Start-Sleep -Seconds 3 }
}
