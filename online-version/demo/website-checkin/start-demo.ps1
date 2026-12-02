# ============================================================
# 网站签到 Demo · 一键启动
#
#   做的事：
#     1. 起一个**独立的演示后端**（库在 demo/demo.db，不碰真实数据）
#     2. 建今天的场次并把签到时间窗放开（默认只有 ±30 分钟）
#     3. 把全场改成「缺勤」，方便演示签到后数字变化
#     4. 生成只带 checkin:write 的演示凭证
#     5. 打印 3 个学生的扫码链接并打开浏览器
#
#   用法：
#     powershell -ExecutionPolicy Bypass -File demo\website-checkin\start-demo.ps1
#     ... -Port 8090 -StudentCount 5 -NoBrowser
# ============================================================
param(
    [int]$Port = 8090,
    [string]$AdminPassword = 'Admin@2026',
    [int]$StudentCount = 3,
    [switch]$NoBrowser
)
$ErrorActionPreference = 'Stop'
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

# ---------- 演示环境准备：独立数据库，绝不碰真实数据 ----------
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
        Write-Host ('   端口 ' + $Port + ' 已有服务，直接使用（数据落在它自己的库里）') -ForegroundColor DarkGray
        return
    } } catch { }

    if (-not (Test-Path $exe)) { throw ('找不到后端，请先构建：' + $exe) }
    # 演示库不存在就让后端自动建库 + 灌种子（admin/Admin@2026 + 28 名学生）
    New-Item -ItemType Directory -Force -Path (Split-Path $demoDb -Parent) | Out-Null
    Start-Process -FilePath $exe -ArgumentList '--headless', '--host', '127.0.0.1', '--port', $Port, '--db', $demoDb, '--site-mode', 'app' -WindowStyle Hidden | Out-Null
    if (-not (Wait-Health)) { throw '后端 25 秒内没有就绪' }
    Write-Host ('   已启动演示后端 ' + $base + '（库：demo\demo.db）') -ForegroundColor DarkGray
}

function Ensure-Session($headers, [int]$PreferredId = 0) {
    $today = (Get-Date).ToString('yyyy-MM-dd')
    if ($PreferredId -gt 0) { return $PreferredId }
    $list = (Invoke-RestMethod ($base + '/api/admin/sessions?limit=80') -Headers $headers).sessions
    $hit = $list | Where-Object { $_.date -eq $today -and $_.course -like '*演示*' } | Select-Object -First 1
    if ($hit) {
        $id = $hit.id
    } else {
        $created = Invoke-RestMethod ($base + '/api/admin/sessions') -Method Post -ContentType 'application/json; charset=utf-8' -Headers $headers -Body (@{ date = $today; course = '线性代数（演示）'; avgTime = '07:52' } | ConvertTo-Json)
        $id = $created.session.id
    }
    # 关键：默认时间窗是「平均签到时间 ±30 分钟」，现在多半已经过了，必须放开
    $null = Invoke-RestMethod ($base + '/api/admin/sessions/' + $id) -Method Patch -ContentType 'application/json; charset=utf-8' -Headers $headers -Body (@{ windowStart = '00:00'; windowEnd = '23:59' } | ConvertTo-Json)
    return $id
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
$sessionId = Ensure-Session $headers
$session = (Invoke-RestMethod ($base + '/api/admin/sessions?limit=80') -Headers $headers).sessions | Where-Object { $_.id -eq $sessionId } | Select-Object -First 1
Write-Host ('   场次 #' + $session.id + '  ' + $session.date + '  ' + $session.course + '  （时间窗 00:00-23:59）') -ForegroundColor DarkGray

# 全场置为缺勤，签到才有数字变化
$students = (Invoke-RestMethod ($base + '/api/admin/students') -Headers $headers).students
$records = $students | ForEach-Object { @{ studentId = $_.id; status = 'absent' } }
$reset = Invoke-RestMethod ($base + '/api/admin/sessions/' + $sessionId + '/attendance') -Method Put -ContentType 'application/json; charset=utf-8' -Headers $headers -Body (@{ records = $records } | ConvertTo-Json -Depth 5)
Write-Host ('   已重置为缺勤：应到 ' + $reset.session.total + ' / 实到 ' + $reset.session.present) -ForegroundColor DarkGray

Write-Host '== 4/5 生成演示凭证 ==' -ForegroundColor Cyan
$client = Invoke-RestMethod ($base + '/api/admin/clients') -Method Post -ContentType 'application/json; charset=utf-8' -Headers $headers -Body (@{ name = ('demo-web-checkin-' + (Get-Random -Maximum 9999)); scopes = 'checkin:write' } | ConvertTo-Json)
$apiKey = $client.apiKey

$destDir = Join-Path $root 'web\demo\website-checkin'
New-Item -ItemType Directory -Force -Path $destDir | Out-Null
Copy-Item (Join-Path $PSScriptRoot 'index.html') (Join-Path $destDir 'index.html') -Force
Write-Host '   学生端页面已就位：web/demo/website-checkin/index.html' -ForegroundColor DarkGray

Write-Host '== 5/5 生成链接 ==' -ForegroundColor Cyan
$query = 'key=' + [uri]::EscapeDataString($apiKey) + '&session=' + $sessionId + '&date=' + $session.date + '&course=' + [uri]::EscapeDataString($session.course)
$pageUrl = $base + '/demo/website-checkin/index.html?' + $query

Write-Host ''
Write-Host '================= 演示信息 =================' -ForegroundColor Green
Write-Host ('  场次     : #' + $session.id + '  ' + $session.date + '  ' + $session.course)
Write-Host ('  演示库   : demo\demo.db（真实库未被改动）')
Write-Host ('  凭证     : ' + $apiKey.Substring(0, 16) + '…（仅演示，结束到后台删除）')
Write-Host ''
Write-Host '  学生扫码链接（带学号，打开即签到）:' -ForegroundColor Yellow
foreach ($s in ($students | Select-Object -First $StudentCount)) {
    $link = $pageUrl + '&sno=' + $s.studentNo + '&name=' + [uri]::EscapeDataString($s.name)
    Write-Host ('    ' + $s.name.PadRight(5) + ' ' + $link)
}
Write-Host ''
Write-Host '  通用链接（手输学号）:' -ForegroundColor Yellow
Write-Host ('    ' + $pageUrl)
Write-Host '=============================================' -ForegroundColor Green
Write-Host ''

if (-not $NoBrowser) { Start-Process $pageUrl }
