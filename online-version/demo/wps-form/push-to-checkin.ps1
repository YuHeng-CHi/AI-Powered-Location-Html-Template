# ============================================================
# WPS 表单签到 Demo：把表单回收的数据推成签到记录
#
#   真实链路：WPS 表单回收 → 导出 Excel/CSV → 本脚本逐行推送
#   落到 /api/checkin（channel=wps），与扫码签到共用同一套：
#   幂等去重、事件留痕、自动重算考勤。
#
#   演示使用独立库 demo/demo.db，不会改动真实数据。
#
#   用法：
#     powershell -ExecutionPolicy Bypass -File demo\wps-form\push-to-checkin.ps1
#     ... -DryRun            只看解析结果不写库
#     ... -Csv 你的导出.csv   -SessionId 12
# ============================================================
param(
    [int]$Port = 8090,
    [string]$AdminPassword = 'Admin@2026',
    [string]$Csv = '',
    [int]$SessionId = 0,
    [switch]$DryRun
)
$ErrorActionPreference = 'Stop'
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$root0 = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
if (-not $Csv) { $Csv = Join-Path $PSScriptRoot 'wps-responses-sample.csv' }
if (-not (Test-Path $Csv)) { throw ('找不到 CSV：' + $Csv) }

# ---------- 演示环境：独立数据库 ----------
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$exe = Join-Path $root 'build\attendance_server.exe'
$base = 'http://127.0.0.1:' + $Port
$demoDb = Join-Path $root 'demo\demo.db'

function Wait-Health([int]$seconds = 25) {
    for ($i = 0; $i -lt ($seconds * 2); $i++) {
        Start-Sleep -Milliseconds 500
        try { $h = Invoke-RestMethod ($base + '/api/health') -TimeoutSec 2; if ($h.ok) { return $true } } catch { }
    }
    return $false
}

function Ensure-DemoServer() {
    try { $h = Invoke-RestMethod ($base + '/api/health') -TimeoutSec 2; if ($h.ok) {
        Write-Host ('   端口 ' + $Port + ' 已有服务，直接使用') -ForegroundColor DarkGray
        return
    } } catch { }
    if (-not (Test-Path $exe)) { throw ('找不到后端：' + $exe) }
    # 演示库不存在就让后端自动建库 + 灌种子（admin/Admin@2026 + 28 名学生）
    # 注意不要复制真实 attendance.db：WAL 模式下直接拷主库会丢最近的写入
    New-Item -ItemType Directory -Force -Path (Split-Path $demoDb -Parent) | Out-Null
    Start-Process -FilePath $exe -ArgumentList '--headless', '--host', '127.0.0.1', '--port', $Port, '--db', $demoDb, '--site-mode', 'app' -WindowStyle Hidden | Out-Null
    if (-not (Wait-Health)) { throw '后端 25 秒内没有就绪' }
    Write-Host ('   已启动演示后端 ' + $base) -ForegroundColor DarkGray
}

function Ensure-Session($headers, [int]$PreferredId = 0) {
    $today = (Get-Date).ToString('yyyy-MM-dd')
    if ($PreferredId -gt 0) {
        $null = Invoke-RestMethod ($base + '/api/admin/sessions/' + $PreferredId) -Method Patch -ContentType 'application/json; charset=utf-8' -Headers $headers -Body (@{ windowStart = '00:00'; windowEnd = '23:59' } | ConvertTo-Json)
        return $PreferredId
    }
    $list = (Invoke-RestMethod ($base + '/api/admin/sessions?limit=80') -Headers $headers).sessions
    $hit = $list | Where-Object { $_.date -eq $today -and $_.course -like '*演示*' } | Select-Object -First 1
    if ($hit) { $id = $hit.id }
    else {
        $created = Invoke-RestMethod ($base + '/api/admin/sessions') -Method Post -ContentType 'application/json; charset=utf-8' -Headers $headers -Body (@{ date = $today; course = '线性代数（演示）'; avgTime = '07:52' } | ConvertTo-Json)
        $id = $created.session.id
    }
    $null = Invoke-RestMethod ($base + '/api/admin/sessions/' + $id) -Method Patch -ContentType 'application/json; charset=utf-8' -Headers $headers -Body (@{ windowStart = '00:00'; windowEnd = '23:59' } | ConvertTo-Json)
    return $id
}

# 读出 4xx 响应体里的原因，别只显示 HTTP 422
function Show-Error($err) {
    $msg = $err.Exception.Message
    try {
        $stream = $err.Exception.Response.GetResponseStream()
        $reader = New-Object System.IO.StreamReader($stream)
        $text = $reader.ReadToEnd()
        if ($text) { $msg = $text }
    } catch { }
    if ($msg.Length -gt 160) { $msg = $msg.Substring(0, 160) }
    return $msg
}

Write-Host ''
Write-Host '== 1/5 准备演示后端 ==' -ForegroundColor Cyan
Ensure-DemoServer

Write-Host '== 2/5 登录 ==' -ForegroundColor Cyan
try {
    $login = Invoke-RestMethod ($base + '/api/auth/login') -Method Post -ContentType 'application/json; charset=utf-8' -Body (@{ username = 'admin'; password = $AdminPassword } | ConvertTo-Json) -ErrorAction Stop
} catch {
    Write-Host ''
    Write-Host '  登录失败：演示库默认管理员密码是 Admin@2026。' -ForegroundColor Yellow
    Write-Host '  如果你连的是已有数据库，请用 -AdminPassword 指定该库的管理员密码。' -ForegroundColor Yellow
    Write-Host ('  当前尝试：' + $AdminPassword + ' @ ' + $base) -ForegroundColor DarkGray
    throw
}
$headers = @{ Authorization = 'Bearer ' + $login.token }
Write-Host ('   ' + $login.user.displayName) -ForegroundColor DarkGray

Write-Host '== 3/5 准备场次 ==' -ForegroundColor Cyan
$sessionId = Ensure-Session $headers $SessionId
$session = (Invoke-RestMethod ($base + '/api/admin/sessions?limit=80') -Headers $headers).sessions | Where-Object { $_.id -eq $sessionId } | Select-Object -First 1
Write-Host ('   场次 #' + $sessionId + '  ' + $session.date + '  ' + $session.course + ' （时间窗已放开）') -ForegroundColor DarkGray

# 全场置缺勤，方便看推送效果
if (-not $DryRun) {
    $studentsAll = (Invoke-RestMethod ($base + '/api/admin/students') -Headers $headers).students
    $records = $studentsAll | ForEach-Object { @{ studentId = $_.id; status = 'absent' } }
    $null = Invoke-RestMethod ($base + '/api/admin/sessions/' + $sessionId + '/attendance') -Method Put -ContentType 'application/json; charset=utf-8' -Headers $headers -Body (@{ records = $records } | ConvertTo-Json -Depth 5)
    Write-Host '   已把全场重置为缺勤，便于观察推送后变化' -ForegroundColor DarkGray
}

Write-Host '== 4/5 读取表单 CSV ==' -ForegroundColor Cyan
$rows = Import-Csv -Path $Csv -Encoding UTF8
Write-Host ('   ' + $Csv)
Write-Host ('   共 ' + $rows.Count + ' 行') -ForegroundColor DarkGray

function Convert-Status([string]$text) {
    $t = ($text + '').Trim()
    if ($t -match '请假|病假|事假') { return 'leave' }
    if ($t -match '迟到') { return 'late' }
    if ($t -match '早退') { return 'early' }
    if ($t -match '缺勤|未到|旷课') { return 'absent' }
    return 'present'
}

Write-Host '== 5/5 逐行推送到 /api/checkin（channel=wps）==' -ForegroundColor Cyan
$ok = 0; $dup = 0; $bad = 0
$today = $session.date
foreach ($row in $rows) {
    $sno = ($row.'学号' + '').Trim()
    $name = ($row.'姓名' + '').Trim()
    $status = Convert-Status $row.'签到状态'
    if (-not $sno) { Write-Host ('  [跳过] ' + $name + ' 缺少学号') -ForegroundColor Yellow; $bad++; continue }

    $payload = @{
        channel = 'wps'
        target = @{ sessionId = $sessionId; student = @{ studentNo = $sno } }
        status = $status
        idempotencyKey = ('wps-' + $today + '-' + $sno)
        evidence = @{ source = 'wps-form'; submittedAt = $row.'提交时间'; note = $row.'备注' }
    } | ConvertTo-Json -Depth 5

    if ($DryRun) { Write-Host ('  [演练] ' + $name + ' ' + $sno + ' -> ' + $status) -ForegroundColor DarkGray; continue }

    try {
        $resp = Invoke-RestMethod ($base + '/api/checkin') -Method Post -ContentType 'application/json; charset=utf-8' -Headers $headers -Body $payload -ErrorAction Stop
        if ($resp.duplicate) { $dup++; $tag = '重复跳过'; $color = 'Yellow' }
        else { $ok++; $tag = '已记录'; $color = 'Green' }
        Write-Host ('  [' + $tag + '] ' + $name.PadRight(5) + ' ' + $sno + '  ' + $status) -ForegroundColor $color
    } catch {
        $bad++
        Write-Host ('  [失败] ' + $name.PadRight(5) + ' ' + $sno + '  ' + (Show-Error $_)) -ForegroundColor Red
    }
}

Write-Host ''
Write-Host '== 结果核对 ==' -ForegroundColor Cyan
$report = Invoke-RestMethod ($base + '/api/report') -Headers $headers
$s = $report.sessions | Where-Object { $_.id -eq $sessionId } | Select-Object -First 1
if ($s) {
    Write-Host ('  场次 #' + $sessionId + '：应到 ' + $s.total + ' / 实到 ' + $s.present + ' / 请假 ' + $s.leave + ' / 迟到 ' + $s.late + ' / 缺勤 ' + $s.absent)
}
Write-Host ('  推送结果：成功 ' + $ok + '，重复 ' + $dup + '，失败 ' + $bad)
Write-Host ''
Write-Host '  可以再跑一次：幂等键保证同一学生同一天只记一次，会全部变成「重复跳过」。' -ForegroundColor DarkGray
