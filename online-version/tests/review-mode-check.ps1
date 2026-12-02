# ============================================================
# review-mode-check.ps1 · 审核模式验收
#
# 目的：证明在 --site-mode review 下
#   1. 对外只有个人空间一页（/ 重定向到 /space/）
#   2. 登录页 / 后台页 / 前端脚本 / 业务图片 全部 404
#   3. 所有能拿到的 HTML 里都不含 注册 / 登录 / 学生 / 签到 等字样
#   4. 图片能正常加载
#   5. API 仍然可用（桌面控制台不受影响）
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File tests\review-mode-check.ps1 [-Port 8190]
# ============================================================
param(
    [int]$Port = 8190,
    [string]$AdminPassword = 'v46k3PeHajA&GX3T'
)

$ErrorActionPreference = 'Stop'
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$root = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $root 'build\attendance_server.exe'
if (-not (Test-Path $exe)) { throw ('未找到可执行文件，请先运行 build.ps1：' + $exe) }

$qtBin = 'D:\AAA_Software\Qt6\6.12.0\msvc2022_64\bin'
if (Test-Path $qtBin) { $env:PATH = $qtBin + ';' + $env:PATH }

$tmp = Join-Path $root 'tests\tmp'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$db = Join-Path $tmp ('review-' + [guid]::NewGuid().ToString('N').Substring(0, 6) + '.db')
Copy-Item (Join-Path $root 'data\attendance.db') $db -Force

$script:pass = 0
$script:fail = 0
$script:failures = New-Object System.Collections.Generic.List[string]

function Check([string]$name, [bool]$condition, [string]$detail = '') {
    if ($condition) {
        $script:pass++
        Write-Host ('  [PASS] ' + $name) -ForegroundColor DarkGreen
    } else {
        $script:fail++
        $suffix = ''
        if ($detail) { $suffix = ' -> ' + $detail }
        $script:failures.Add($name + $suffix)
        Write-Host ('  [FAIL] ' + $name + $suffix) -ForegroundColor Red
    }
}

$base = 'http://127.0.0.1:' + $Port

function Get-Status([string]$path) {
    # 用 HttpWebRequest 而不是 Invoke-WebRequest：后者在 -MaximumRedirection 0 时
    # 会吞掉 3xx 响应，拿不到真实状态码。
    $req = [System.Net.HttpWebRequest]::Create($base + $path)
    $req.AllowAutoRedirect = $false
    $req.Method = 'GET'
    $req.Timeout = 8000
    try {
        $resp = $req.GetResponse()
        $code = [int]$resp.StatusCode
        $resp.Close()
        return $code
    } catch [System.Net.WebException] {
        if ($_.Exception.Response) { return [int]$_.Exception.Response.StatusCode }
        return 0
    }
}

function Get-Body([string]$path) {
    try {
        $r = Invoke-WebRequest -Uri ($base + $path) -UseBasicParsing -ErrorAction Stop
        return $r.Content
    } catch {
        $resp = $_.Exception.Response
        if ($null -eq $resp) { throw }
        $reader = New-Object System.IO.StreamReader($resp.GetResponseStream())
        return $reader.ReadToEnd()
    }
}

Write-Host ''
Write-Host ('== 启动审核模式服务：' + $exe) -ForegroundColor Cyan
$proc = Start-Process -FilePath $exe -PassThru -WindowStyle Hidden -ArgumentList @(
    '--headless', '--host', '127.0.0.1', '--port', $Port, '--db', $db, '--site-mode', 'review')

try {
    $ready = $false
    for ($i = 0; $i -lt 60; $i++) {
        Start-Sleep -Milliseconds 250
        try {
            $h = Invoke-RestMethod -Uri ($base + '/api/health') -ErrorAction Stop
            if ($h.ok) { $ready = $true; break }
        } catch { }
    }
    if (-not $ready) { throw '服务在 15 秒内没有就绪' }

    Write-Host ''
    Write-Host '-- 根路径与个人空间 --' -ForegroundColor Cyan
    $rootStatus = Get-Status '/'
    Check '根路径返回重定向（302）' ($rootStatus -eq 302) ('status=' + $rootStatus)
    $rootReq = [System.Net.HttpWebRequest]::Create($base + '/')
    $rootReq.AllowAutoRedirect = $false
    $rootResp = $rootReq.GetResponse()
    $location = $rootResp.Headers['Location']
    $rootResp.Close()
    Check '重定向目标为 /space/' ($location -eq '/space/') ('Location=' + $location)

    $space = Invoke-WebRequest -Uri ($base + '/space/') -UseBasicParsing
    Check '个人空间可访问（200）' ($space.StatusCode -eq 200)
    Check 'Content-Type 为 HTML' ($space.Headers['Content-Type'] -match 'text/html')

    $html = $space.Content
    Check '页面含站点标题' ($html -match '<h1>')
    Check '页面引用了照片' ($html -match 'hero-autumn[.]webp' -and $html -match 'photo-building[.]webp' -and $html -match 'photo-eaves[.]webp')
    Check '页面不含任何脚本' ($html -notmatch '<script')
    Check '页面不引用 /src 或 /assets' ($html -notmatch '/src/' -and $html -notmatch '/assets/')

    Write-Host ''
    Write-Host '-- 注册 / 登录信息必须彻底消失 --' -ForegroundColor Cyan
    $forbidden = @('注册', '登录', '登陆', '学生', '签到', '课堂', '考勤', '密码', '邀请码', '账号', 'admin', 'Sign up', 'Sign in')
    foreach ($word in $forbidden) {
        Check ('HTML 不含「' + $word + '」') ($html -notmatch [regex]::Escape($word))
    }

    Write-Host ''
    Write-Host '-- 应用页面必须 404 --' -ForegroundColor Cyan
    foreach ($page in @('/login.html', '/index.html', '/admin.html', '/space/../login.html')) {
        $status = Get-Status $page
        Check ('GET ' + $page + ' → 404') ($status -eq 404) ('status=' + $status)
    }
    foreach ($asset in @('/src/js/api.js', '/src/css/app.css', '/assets/building-2048.webp')) {
        $status = Get-Status $asset
        Check ('GET ' + $asset + ' → 404') ($status -eq 404) ('status=' + $status)
    }

    Write-Host ''
    Write-Host '-- 个人空间自身资源可用 --' -ForegroundColor Cyan
    foreach ($img in @('/space/img/hero-autumn.webp', '/space/img/photo-building.webp', '/space/img/photo-eaves.webp')) {
        $status = Get-Status $img
        Check ('图片可用 ' + $img) ($status -eq 200) ('status=' + $status)
    }
    $css = Get-Status '/space/style.css'
    Check '样式表可用' ($css -eq 200) ('status=' + $css)

    Write-Host ''
    Write-Host '-- 缓存与压缩 --' -ForegroundColor Cyan
    $resp = Invoke-WebRequest -Uri ($base + '/space/style.css') -UseBasicParsing
    Check '静态资源带 ETag' ([bool]$resp.Headers['ETag'])
    Check '静态资源带 Cache-Control' ([bool]$resp.Headers['Cache-Control'])
    $etag = $resp.Headers['ETag']
    if ($etag -is [array]) { $etag = $etag[0] }
    $second = Get-Status '/space/style.css'
    Check '重复请求仍返回 200（无 If-None-Match 时）' ($second -eq 200)

    Write-Host ''
    Write-Host '-- API 必须全部关闭（只留探活） --' -ForegroundColor Cyan
    $health = Get-Status '/api/health'
    Check '/api/health 仍可用（探活）' ($health -eq 200) ('status=' + $health)

    # 注册接口是最要紧的一条：页面藏得住，接口藏不住。
    foreach ($api in @('/api/auth/register', '/api/auth/login', '/api/auth/students', '/api/admin/overview', '/api/report')) {
        $st = Get-Status $api
        Check ('GET ' + $api + ' → 404') ($st -eq 404) ('status=' + $st)
    }

    # POST 注册也必须被拦（有人直接打接口就能建号，这是最大的漏点）
    $regReq = [System.Net.HttpWebRequest]::Create($base + '/api/auth/register')
    $regReq.Method = 'POST'
    $regReq.ContentType = 'application/json; charset=utf-8'
    $regReq.AllowAutoRedirect = $false
    $payload = [System.Text.Encoding]::UTF8.GetBytes('{"username":"probe01","password":"Probe@2026","studentNo":"2024010101"}')
    $regReq.ContentLength = $payload.Length
    $stream = $regReq.GetRequestStream()
    $stream.Write($payload, 0, $payload.Length)
    $stream.Close()
    $regStatus = 0
    try {
        $rr = $regReq.GetResponse()
        $regStatus = [int]$rr.StatusCode
        $rr.Close()
    } catch [System.Net.WebException] {
        if ($_.Exception.Response) { $regStatus = [int]$_.Exception.Response.StatusCode }
    }
    Check 'POST 注册接口被拦截（404）' ($regStatus -eq 404) ('status=' + $regStatus)

} finally {
    if ($proc -and -not $proc.HasExited) {
        try { $proc.Kill(); $proc.WaitForExit(3000) | Out-Null } catch { }
    }
    Remove-Item $db -Force -ErrorAction SilentlyContinue
    Remove-Item ($db + '-wal') -Force -ErrorAction SilentlyContinue
    Remove-Item ($db + '-shm') -Force -ErrorAction SilentlyContinue
}

Write-Host ''
Write-Host '============================================================' -ForegroundColor Cyan
Write-Host ('  通过 ' + $script:pass + ' 项，失败 ' + $script:fail + ' 项') -ForegroundColor $(if ($script:fail -eq 0) { 'Green' } else { 'Red' })
if ($script:fail -gt 0) {
    Write-Host '  失败明细：' -ForegroundColor Red
    foreach ($f in $script:failures) { Write-Host ('   - ' + $f) -ForegroundColor Red }
}
Write-Host '============================================================' -ForegroundColor Cyan
if ($script:fail -gt 0) { exit 1 } else { exit 0 }
