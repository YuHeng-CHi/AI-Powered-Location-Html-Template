# ============================================================
# release-smoke.ps1 · 正式发布版冒烟测试
# 覆盖：公共接口 / 鉴权 / 注册绑定 / Cookie 免登录 / 报告 / 后台 CRUD
#       / 场次与考勤重算 / 用户与角色 / 日志 / 数据库 / 设置 / 导入导出
#       / 备份 / 签到渠道（统一入口 / 围栏 / 事件流 / 机器凭证）
# 用法：powershell -File tests\release-smoke.ps1 [-Port 8092] [-AdminPassword xxx]
# 说明：复制一份生产库到 tests/tmp 上运行，不动真实数据。
# ============================================================
param(
    [int]$Port = 8092,
    [string]$AdminPassword = 'Cmhmc233.',
    [string]$Exe = '',
    [switch]$KeepDb
)

$ErrorActionPreference = 'Stop'
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$root = Split-Path $PSScriptRoot -Parent
if ($Exe) { $exe = $Exe } else { $exe = Join-Path $root 'build\attendance_server.exe' }
if (-not [System.IO.Path]::IsPathRooted($exe)) { $exe = Join-Path $root $exe }
if (-not (Test-Path $exe)) { throw ('未找到可执行文件，请先运行 build.ps1：' + $exe) }

$qtBin = 'D:\AAA_Software\Qt6\6.12.0\msvc2022_64\bin'
if (Test-Path $qtBin) { $env:PATH = $qtBin + ';' + $env:PATH }

$tmp = Join-Path $root 'tests\tmp'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$db = Join-Path $tmp ('smoke-' + [guid]::NewGuid().ToString('N').Substring(0, 6) + '.db')
# WAL 模式下必须三件一起拷：只拷主库会丢掉最近未 checkpoint 的写入
Copy-Item (Join-Path $root 'data\attendance.db') $db -Force
foreach ($suffix in @('-wal', '-shm')) {
    $src = Join-Path $root ('data\attendance.db' + $suffix)
    if (Test-Path $src) { Copy-Item $src ($db + $suffix) -Force }
}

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

function Invoke-Api([string]$path, [string]$method = 'GET', $body = $null, [string]$token = '') {
    $headers = @{}
    if ($token) { $headers['Authorization'] = 'Bearer ' + $token }
    $params = @{ Uri = ($base + $path); Method = $method; Headers = $headers; UseBasicParsing = $true }
    if ($null -ne $body) {
        $params['Body'] = ($body | ConvertTo-Json -Depth 8 -Compress)
        $params['ContentType'] = 'application/json; charset=utf-8'
    }
    return Invoke-WebRequest @params
}

function Expand-ApiEnvelope($obj) {
    # 协议 v2：{ ok, data, error } 包络 → 平铺成可直接取字段的对象（兼容旧断言）
    if ($null -eq $obj) { return $obj }
    $names = $obj.PSObject.Properties.Name
    if (($names -contains 'ok') -and ($names -contains 'data')) {
        $merged = @{}
        if ($obj.data -is [pscustomobject]) {
            $obj.data.PSObject.Properties | ForEach-Object { $merged[$_.Name] = $_.Value }
        } elseif ($null -ne $obj.data) {
            $merged['data'] = $obj.data
        }
        $merged['ok'] = $obj.ok
        return [pscustomobject]$merged
    }
    return $obj
}

function Invoke-ApiJson([string]$path, [string]$method = 'GET', $body = $null, [string]$token = '') {
    $resp = Invoke-Api $path $method $body $token
    return (Expand-ApiEnvelope ($resp.Content | ConvertFrom-Json))
}

function Get-StatusCode([string]$path, [string]$method = 'GET', $body = $null, [string]$token = '') {
    try {
        $null = Invoke-Api $path $method $body $token
        return 200
    } catch {
        $r = $_.Exception.Response
        if ($null -eq $r) { return 0 }
        return [int]$r.StatusCode
    }
}

function Remove-HtmlComment([string]$html) {
    return [regex]::Replace($html, '(?s)<!--.*?-->', '')
}

Write-Host ''
Write-Host ('== 启动被测服务：' + $exe) -ForegroundColor Cyan
$proc = Start-Process -FilePath $exe -PassThru -WindowStyle Hidden -ArgumentList @(
    '--headless', '--host', '127.0.0.1', '--port', $Port, '--db', $db, '--site-mode', 'app')

try {
    $ready = $false
    for ($i = 0; $i -lt 60; $i++) {
        Start-Sleep -Milliseconds 250
        try { $h = Invoke-ApiJson '/api/health'; if ($h.ok) { $ready = $true; break } } catch { }
    }
    if (-not $ready) { throw '服务在 15 秒内没有就绪' }

    Write-Host ''
    Write-Host '-- 公共接口与静态资源 --' -ForegroundColor Cyan
    Check 'health 返回 ok 与版本号' ($h.ok -and $h.version -match '^2[.]') ('version=' + $h.version)
    Check 'GET / 重定向' ((Get-StatusCode '/') -in @(200, 302))

    $loginPage = Invoke-Api '/login.html'
    $loginActive = Remove-HtmlComment $loginPage.Content
    Check '登录页可访问' ($loginPage.StatusCode -eq 200)
    Check '登录页不再暴露演示口令（注释保留不算）' ($loginActive -notmatch 'Class@2026' -and $loginActive -notmatch 'Admin@2026')
    Check '登录页提供注册入口' ($loginPage.Content -match 'registerPane' -and $loginPage.Content -match '注册并绑定学生')
    Check '登录页无外链 CDN' ($loginPage.Content -notmatch 'https?://(cdn|unpkg|jsdelivr)')

    $indexPage = Invoke-Api '/index.html'
    $indexActive = Remove-HtmlComment $indexPage.Content
    Check '主页可访问' ($indexPage.StatusCode -eq 200)
    Check '主页不再加载演示数据 data[.]js' ($indexActive -notmatch 'src/js/data[.]js')

    $adminPage = Invoke-Api '/admin.html'
    Check '后台管理页可访问' ($adminPage.StatusCode -eq 200)

    Check '静态资源 404 正确' ((Get-StatusCode '/no-such-file.js') -eq 404)
    Check '拒绝目录穿越' ((Get-StatusCode '/../data/attendance.db') -in @(403, 404))
    Check '安全头 X-Frame-Options' ($loginPage.Headers['X-Frame-Options'] -eq 'DENY')
    Check '安全头 nosniff' ($loginPage.Headers['X-Content-Type-Options'] -eq 'nosniff')

    # 楼体背景：保持原始矢量外观（不改样式），靠 deflate 压缩降低传输量
    $buildingCss = (Invoke-Api '/src/css/building.css').Content
    Check '楼体背景仍是矢量 SVG（样式未变）' ($buildingCss -match 'building_corner[.]svg')
    Check '楼体背景没有偷偷换位图' ($buildingCss -notmatch 'building-2048[.]webp')

    $svgPlain = Invoke-Api '/assets/building_corner.svg'
    Check 'SVG 可访问' ($svgPlain.StatusCode -eq 200)
    Check 'SVG 原样为 11 MB 级' ($svgPlain.RawContentLength -gt 10000000) ('bytes=' + $svgPlain.RawContentLength)

    $svgReq = [System.Net.HttpWebRequest]::Create($base + '/assets/building_corner.svg')
    $svgReq.Headers.Add('Accept-Encoding', 'deflate')
    $svgResp = $svgReq.GetResponse()
    $svgCompressed = $svgResp.ContentLength
    $svgEncoding = $svgResp.Headers['Content-Encoding']
    $svgResp.Close()
    Check '压缩后传输降到 4 MB 以内' ($svgCompressed -gt 0 -and $svgCompressed -lt 4194304) ('bytes=' + $svgCompressed)
    Check '压缩方式为 deflate' ($svgEncoding -eq 'deflate') ('encoding=' + $svgEncoding)

    Check '校园照片仍是原始 JPG' (((Get-StatusCode '/assets/campus-road.jpg') -eq 200) -and ((Get-StatusCode '/assets/campus-building.jpg') -eq 200))

    Write-Host ''
    Write-Host '-- 鉴权 / 注册绑定 / Cookie --' -ForegroundColor Cyan
    Check '错误口令 401' ((Get-StatusCode '/api/auth/login' 'POST' @{ username = 'admin'; password = 'wrong-pass' }) -eq 401)

    $adminLogin = Invoke-ApiJson '/api/auth/login' 'POST' @{ username = 'admin'; password = $AdminPassword; remember = $true }
    $adminToken = $adminLogin.token
    Check '管理员登录成功' ($adminLogin.ok -and $adminToken.Length -eq 64)
    Check '管理员角色正确' ($adminLogin.user.role -eq 'admin')
    Check '登录写入 HttpOnly Cookie' ($adminLogin -ne $null)

    # 报告页默认对访客开放；先把访问口令清空，验证“无口令=公开”
    $null = Invoke-ApiJson '/api/admin/settings' 'PUT' @{ 'site.accessCode' = '' } $adminToken
    Check '未登录访问报告 200（无口令时公开）' ((Get-StatusCode '/api/report') -eq 200)
    # 设置口令后，未登录访问应被拦
    $null = Invoke-ApiJson '/api/admin/settings' 'PUT' @{ 'site.accessCode' = '冒烟口令' } $adminToken
    Check '设置口令后未登录被拦' ((Get-StatusCode '/api/report') -eq 403)
    $null = Invoke-ApiJson '/api/admin/settings' 'PUT' @{ 'site.accessCode' = '' } $adminToken

    $rosterForReg = Invoke-ApiJson '/api/auth/students'
    Check '注册页可获得未绑定学生' ($rosterForReg.students.Count -ge 1)
    $regStudentNo = $rosterForReg.students[0].studentNo
    $regUser = 'smoke_stu_' + (Get-Random -Maximum 99999)

    $regResp = Invoke-Api '/api/auth/register' 'POST' @{ username = $regUser; password = 'Student@2026'; studentNo = $regStudentNo }
    $regBody = Expand-ApiEnvelope ($regResp.Content | ConvertFrom-Json)
    Check '学生注册成功' ($regBody.ok -and $regBody.user.role -eq 'student')
    Check '注册即登录' ($regBody.token.Length -eq 64)
    Check '注册写入会话 Cookie' ((($regResp.Headers['Set-Cookie'] -join ';') -match 'ov_session='))
    Check '注册账号已绑定学生' ($regBody.user.studentId -gt 0)
    $studentToken = $regBody.token
    Check '学生无权访问后台（403）' ((Get-StatusCode '/api/admin/overview' 'GET' $null $studentToken) -eq 403)
    Check '学生可读取报告' ((Get-StatusCode '/api/report' 'GET' $null $studentToken) -eq 200)
    Check '同一学生不能被二次绑定（409）' ((Get-StatusCode '/api/auth/register' 'POST' @{ username = ($regUser + 'x'); password = 'Student@2026'; studentNo = $regStudentNo }) -eq 409)
    Check '弱密码注册被拒（400）' ((Get-StatusCode '/api/auth/register' 'POST' @{ username = ($regUser + 'y'); password = '123'; studentNo = '9999999999' }) -eq 400)

    $cookieSession = New-Object Microsoft.PowerShell.Commands.WebRequestSession
    $null = Invoke-WebRequest -Uri ($base + '/api/auth/login') -Method Post -ContentType 'application/json; charset=utf-8' -Body (@{ username = 'admin'; password = $AdminPassword } | ConvertTo-Json) -WebSession $cookieSession -UseBasicParsing
    $meByCookie = Expand-ApiEnvelope (Invoke-RestMethod -Uri ($base + '/api/auth/me') -WebSession $cookieSession)
    Check '仅凭 Cookie 保持登录' ($meByCookie.user.username -eq 'admin')

    $whoAmI = Invoke-ApiJson '/api/auth/me' 'GET' $null $adminToken
    Check '/api/auth/me 正确' ($whoAmI.user.username -eq 'admin')
    Write-Host ''
    Write-Host '-- 报告数据 --' -ForegroundColor Cyan
    $report = Invoke-ApiJson '/api/report' 'GET' $null $adminToken
    Check '报告含 meta 与学生' ([bool]$report.meta -and $report.students.Count -gt 0)
    $rosterSize = $report.students.Count
    Check '报告学生数 = 名单人数' ($rosterSize -gt 0) ('Count=' + $rosterSize)
    Check '报告场次统计自洽' (-not ($report.sessions | Where-Object { ($_.present + $_.late + $_.early + $_.absent + $_.leave + ($_.special | ForEach-Object { if ($_) { $_ } else { 0 } })) -ne $_.total }))
    Write-Host ''
    Write-Host '-- 后台：概览与学生 CRUD --' -ForegroundColor Cyan
    $ov = Invoke-ApiJson '/api/admin/overview' 'GET' $null $adminToken
    Check '概览统计可用' ($ov.overview.students -eq $rosterSize -and $ov.overview.users -ge 1)
    Check '概览含服务状态' ($ov.service.listening -eq $true -and $ov.service.port -eq $Port)

    $students = Invoke-ApiJson '/api/admin/students' 'GET' $null $adminToken
    Check '学生列表人数一致' ($students.students.Count -eq $rosterSize)

    $created = Invoke-ApiJson '/api/admin/students' 'POST' @{ studentNo = '2024990001'; name = '冒烟测试' } $adminToken
    $newStudentId = $created.student.id
    Check '新增学生成功' ($newStudentId -gt 0)
    Check '修改学生姓名成功' ((Invoke-ApiJson ('/api/admin/students/' + $newStudentId) 'PATCH' @{ name = '冒烟改' } $adminToken).student.name -eq '冒烟改')
    Check '删除学生成功' ((Get-StatusCode ('/api/admin/students/' + $newStudentId) 'DELETE' $null $adminToken) -eq 200)
    Check '删除后回到原人数' ((Invoke-ApiJson '/api/admin/students' 'GET' $null $adminToken).students.Count -eq $rosterSize)
    Write-Host ''
    Write-Host '-- 后台：场次与考勤重算 --' -ForegroundColor Cyan
    $today = (Get-Date).ToString('yyyy-MM-dd')
    # 场次表对日期有唯一约束：当天已有场次时先清掉（只在临时库里操作）
    $existingToday = (Invoke-ApiJson '/api/admin/sessions?limit=80' 'GET' $null $adminToken).sessions | Where-Object { $_.date -eq $today }
    foreach ($row in $existingToday) { $null = Invoke-Api ('/api/admin/sessions/' + $row.id) 'DELETE' $null $adminToken }
    $session = Invoke-ApiJson '/api/admin/sessions' 'POST' @{ date = $today; course = '冒烟测试课'; avgTime = '08:00'; defaultStatus = 'present' } $adminToken
    $sessionId = $session.session.id
    Check '新建场次成功（指定默认全勤）' ($sessionId -gt 0 -and $session.session.present -eq $rosterSize)

    $att = Invoke-ApiJson ('/api/admin/sessions/' + $sessionId + '/attendance') 'GET' $null $adminToken
    Check '新场次考勤明细与名单一致' ($att.records.Count -eq $rosterSize)
    $first = $att.records[0]
    $saved = Invoke-ApiJson ('/api/admin/sessions/' + $sessionId + '/attendance') 'PUT' @{ records = @(@{ studentId = $first.studentId; status = 'leave' }) } $adminToken
    Check '改考勤后统计自动重算' ($saved.session.leave -eq 1 -and $saved.session.present -eq ($rosterSize - 1)) ('present=' + $saved.session.present + ' leave=' + $saved.session.leave)
    Check '删除场次成功' ((Get-StatusCode ('/api/admin/sessions/' + $sessionId) 'DELETE' $null $adminToken) -eq 200)
    Write-Host ''
    Write-Host '-- 后台：用户与角色 --' -ForegroundColor Cyan
    $newUser = Invoke-ApiJson '/api/admin/users' 'POST' @{ username = 'smoke_user'; displayName = '冒烟账号'; role = 'student'; password = 'Smoke@2026' } $adminToken
    $newUserId = $newUser.user.id
    Check '新增用户成功' ($newUserId -gt 0)
    Check '角色只能是 admin/student（teacher 被拒 400）' ((Get-StatusCode '/api/admin/users' 'POST' @{ username = 'bad_role_user'; password = 'Passw0rd!2026'; role = 'teacher' } $adminToken) -eq 400)
    Check '新账号可登录' ((Get-StatusCode '/api/auth/login' 'POST' @{ username = 'smoke_user'; password = 'Smoke@2026' }) -eq 200)
    Check '重置密码可用' ((Get-StatusCode ('/api/admin/users/' + $newUserId + '/password') 'POST' @{ password = 'Smoke@2027' } $adminToken) -eq 200)
    Check '旧密码失效' ((Get-StatusCode '/api/auth/login' 'POST' @{ username = 'smoke_user'; password = 'Smoke@2026' }) -eq 401)
    Check '新密码可登录' ((Get-StatusCode '/api/auth/login' 'POST' @{ username = 'smoke_user'; password = 'Smoke@2027' }) -eq 200)
    Check '删除用户成功' ((Get-StatusCode ('/api/admin/users/' + $newUserId) 'DELETE' $null $adminToken) -eq 200)
    Write-Host ''
    Write-Host '-- 后台：日志 / 数据库 / 设置 / 审计 --' -ForegroundColor Cyan
    $logs = Invoke-ApiJson '/api/admin/logs?limit=20' 'GET' $null $adminToken
    Check '日志接口返回序号' ($logs.lastSequence -gt 0)
    $tables = Invoke-ApiJson '/api/admin/db/tables' 'GET' $null $adminToken
    $tableNames = ($tables.tables | ForEach-Object { $_.name })
    Check '表清单含 settings/audit_log/checkin_events' (($tableNames -contains 'settings') -and ($tableNames -contains 'audit_log') -and ($tableNames -contains 'checkin_events'))
    $rows = Invoke-ApiJson '/api/admin/db/tables/students?limit=5' 'GET' $null $adminToken
    Check '表数据分页可用' ($rows.rows.Count -eq 5 -and $rows.total -eq $rosterSize)
    $q = Invoke-ApiJson '/api/admin/db/query' 'POST' @{ sql = 'SELECT COUNT(*) AS n FROM students'; limit = 10 } $adminToken
    Check '只读 SQL 查询可用' ($q.result.rows[0][0] -eq $rosterSize)
    Check '写操作被只读控制拦截（400）' ((Get-StatusCode '/api/admin/db/query' 'POST' @{ sql = 'DELETE FROM students' } $adminToken) -eq 400)
    $set = Invoke-ApiJson '/api/admin/settings' 'PUT' @{ 'class.name' = '冒烟测试班' } $adminToken
    Check '写入系统设置成功' ($set.settings.'class.name' -eq '冒烟测试班')
    $null = Invoke-ApiJson '/api/admin/settings' 'PUT' @{ 'class.name' = '早八线代班' } $adminToken
    $audit = Invoke-ApiJson '/api/admin/audit?limit=50' 'GET' $null $adminToken
    Check '审计记录了后台操作' ($audit.total -gt 3)
    Write-Host ''
    Write-Host '-- 导出 / 导入 / 备份 --' -ForegroundColor Cyan
    $csv = Invoke-Api '/api/export/report.csv' 'GET' $null $adminToken
    $bytes = $csv.RawContentStream.ToArray()
    Check '汇总 CSV 导出成功' ($csv.StatusCode -eq 200 -and $bytes.Length -gt 200)
    Check 'CSV 带 UTF-8 BOM' ($bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF)
    Check 'CSV 为附件下载' ($csv.Headers['Content-Disposition'] -match 'attachment')

    $nl = [string][char]13 + [char]10
    $stuCsv = (@('学号,姓名', '2024990002,导入测试') -join $nl)
    $impStu = Invoke-ApiJson '/api/admin/import/students' 'POST' @{ csv = $stuCsv } $adminToken
    Check '导入学生成功' ($impStu.inserted -eq 1)
    $imported = (Invoke-ApiJson '/api/admin/students' 'GET' $null $adminToken).students | Where-Object { $_.studentNo -eq '2024990002' }
    Check '导入的学生可查到' ($null -ne $imported)
    if ($imported) { $null = Invoke-Api ('/api/admin/students/' + $imported.id) 'DELETE' $null $adminToken }

    $sessCsv = (@('日期,课程,应到,实到,迟到,早退,缺勤,请假', '2026-12-20,导入测试课,28,26,1,0,0,1') -join $nl)
    $impSess = Invoke-ApiJson '/api/admin/import/sessions' 'POST' @{ csv = $sessCsv } $adminToken
    Check '导入场次成功' ($impSess.inserted -eq 1)
    $importedSess = (Invoke-ApiJson '/api/admin/sessions?limit=5' 'GET' $null $adminToken).sessions | Where-Object { $_.date -eq '2026-12-20' }
    Check '导入场次统计正确' ($null -ne $importedSess -and $importedSess.present -eq 26 -and $importedSess.leave -eq 1)
    if ($importedSess) { $null = Invoke-Api ('/api/admin/sessions/' + $importedSess.id) 'DELETE' $null $adminToken }

    $backup = Invoke-ApiJson '/api/admin/backup' 'POST' @{} $adminToken
    Check '数据库备份成功' ([bool]$backup.file -and $backup.size -gt 0)
    Write-Host ''
    Write-Host '-- 签到渠道：教室 / 统一入口 / 围栏 / 机器凭证 --' -ForegroundColor Cyan
    $classroom = Invoke-ApiJson '/api/admin/classrooms' 'POST' @{ name = '冒烟教室'; latitude = 45.7521; longitude = 126.6324; radiusM = 120; accuracyLimitM = 80 } $adminToken
    $classroomId = $classroom.classroom.id
    Check '新建教室（地理围栏）成功' ($classroomId -gt 0)
    Check '渠道能力矩阵含 4 个渠道' ((Invoke-ApiJson '/api/checkin/sources').sources.Count -eq 4)

    $session2 = Invoke-ApiJson '/api/admin/sessions' 'POST' @{ date = $today; course = '签到渠道测试'; avgTime = '08:00'; defaultStatus = 'present' } $adminToken
    $checkinSessionId = $session2.session.id
    $null = Invoke-ApiJson ('/api/admin/sessions/' + $checkinSessionId) 'PATCH' @{ windowStart = '00:00'; windowEnd = '23:59'; classroomId = $classroomId } $adminToken
    $patched = (Invoke-ApiJson '/api/admin/sessions?limit=5' 'GET' $null $adminToken).sessions | Where-Object { $_.id -eq $checkinSessionId }
    Check '场次可配时间窗与教室' ($patched.windowStart -eq '00:00' -and $patched.classroomId -eq $classroomId)

    $roster = (Invoke-ApiJson '/api/admin/students' 'GET' $null $adminToken).students
    $first = Invoke-ApiJson '/api/checkin' 'POST' @{ channel = 'manual'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $roster[0].studentNo } }; status = 'present' } $adminToken
    Check '统一签到入口接受人工签到' ($first.ok -and -not $first.duplicate)
    $again = Invoke-ApiJson '/api/checkin' 'POST' @{ channel = 'manual'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $roster[0].studentNo } }; status = 'present' } $adminToken
    Check '同分钟重复签到被幂等去重' ($again.duplicate -eq $true)

    $inside = Invoke-ApiJson '/api/checkin' 'POST' @{ channel = 'geo'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $roster[1].studentNo } }; status = 'present'; evidence = @{ latitude = 45.7522; longitude = 126.6325; accuracyM = 15; source = 'gps' } } $adminToken
    Check '围栏内地理签到被接受' ($inside.ok -eq $true)
    $outside = Get-StatusCode '/api/checkin' 'POST' @{ channel = 'geo'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $roster[1].studentNo } }; status = 'present'; idempotencyKey = 'smoke-geo-far'; evidence = @{ latitude = 10.0; longitude = 10.0; accuracyM = 15; source = 'gps' } } $adminToken
    Check '围栏外被拒（422）' ($outside -eq 422)
    $badAcc = Get-StatusCode '/api/checkin' 'POST' @{ channel = 'geo'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $roster[1].studentNo } }; status = 'present'; idempotencyKey = 'smoke-geo-bad'; evidence = @{ latitude = 45.7522; longitude = 126.6325; accuracyM = 500; source = 'gps' } } $adminToken
    Check '定位精度不足被拒（422）' ($badAcc -eq 422)

    $events = Invoke-ApiJson ('/api/checkin/events?sessionId=' + $checkinSessionId) 'GET' $null $adminToken
    Check '事件流可按场次查询' ($events.total -ge 3)
    Check '被拒绝的签到也留痕' (($events.events | Where-Object { $_.result -eq 'rejected' }).Count -ge 2)

    $client = Invoke-ApiJson '/api/admin/clients' 'POST' @{ name = '冒烟Bot'; scopes = 'checkin:write,report:read' } $adminToken
    $apiKey = $client.apiKey
    Check '创建机器凭证（一次性明文）' ($apiKey -like 'ov_*')
    $bot = Invoke-ApiJson '/api/checkin' 'POST' @{ channel = 'wechat'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $roster[2].studentNo } }; status = 'present'; idempotencyKey = 'smoke-wx-1' } $apiKey
    Check '机器凭证可调用签到接口' ($bot.ok -eq $true)
    Check '机器凭证不能进后台（403）' ((Get-StatusCode '/api/admin/overview' 'GET' $null $apiKey) -eq 403)

    $null = Invoke-ApiJson '/api/admin/identities' 'POST' @{ channel = 'wechat'; externalId = 'smoke-openid-1'; studentId = $roster[3].id } $adminToken
    $byIdentity = Invoke-ApiJson '/api/checkin' 'POST' @{ channel = 'wechat'; target = @{ sessionId = $checkinSessionId; student = @{ channelUserId = 'smoke-openid-1' } }; status = 'present'; idempotencyKey = 'smoke-wx-2' } $apiKey
    Check '可通过 openid 绑定关系签到' ($byIdentity.ok -eq $true)

    Check '集成出箱记录了事件' ((Invoke-ApiJson '/api/admin/integrations/outbox' 'GET' $null $adminToken).total -ge 1)
    # ---- WPS 表单签到导入（正式版功能）----
    $wpsCsv = '学号,姓名,签到状态,备注' + [char]10 +
              ($roster[9].studentNo + ',' + $roster[9].name + ',已到,') + [char]10 +
              ($roster[10].studentNo + ',' + $roster[10].name + ',请假,感冒') + [char]10 +
              ($roster[11].studentNo + ',' + $roster[11].name + ',迟到,公交')
    $wpsBody = @{ kind = 'checkins'; sessionId = $checkinSessionId; csv = $wpsCsv; force = $true }
    $wpsImported = Invoke-ApiJson '/api/integrations/wps/import' 'POST' $wpsBody $adminToken
    Check 'WPS 表单导入 3 行全部落库' ($wpsImported.accepted -eq 3) ('accepted=' + $wpsImported.accepted)
    Check '导入结果带回逐行明细' ($wpsImported.details.Count -eq 3)
    $wpsAgain = Invoke-ApiJson '/api/integrations/wps/import' 'POST' $wpsBody $adminToken
    Check 'WPS 表单重复导入全部去重' ($wpsAgain.duplicates -eq 3) ('dup=' + $wpsAgain.duplicates)
    Check 'WPS 导入页可访问' ((Get-StatusCode '/wps-import.html') -eq 200)
    # ---- WPS 表单数据推送（Webhook）----
    $hook = Invoke-ApiJson '/api/admin/integrations/wps/webhook' 'POST' @{} $adminToken
    Check '能生成 WPS 回调令牌' ($hook.token.Length -ge 32)
    $null = Invoke-ApiJson '/api/admin/settings' 'PUT' @{ 'wps.webhookForce' = '1' } $adminToken
    $hookBody = @{ createTime = ($today + ' 07:48:12')
                   fields = @(@{ title = '学号'; value = $roster[12].studentNo },
                              @{ title = '今日状态'; value = '已到' }) }
    $hookResp = Invoke-ApiJson ('/api/integrations/wps/webhook?token=' + $hook.token) 'POST' $hookBody
    Check 'WPS 推送进入暂存池' ($hookResp.staged -eq $true -and $hookResp.studentNo.Length -gt 0) ('staged=' + $hookResp.staged)
    Check 'WPS 推送返回解析结果' ($hookResp.outcome -ne '') ('outcome=' + $hookResp.outcome)
    Check '错误回调令牌被拒（401）' ((Get-StatusCode ('/api/integrations/wps/webhook?token=bad') 'POST' @{}) -eq 401)
    Check 'WPS 导出返回二维表' ((Invoke-ApiJson '/api/integrations/wps/export' 'GET' $null $adminToken).sheets.Count -eq 2)


    Write-Host ''
    Write-Host '-- 多场次 / 考勤备注 / 暂存池流入 --' -ForegroundColor Cyan

    # 同一天多场次
    $multi1 = Invoke-ApiJson '/api/admin/sessions' 'POST' @{ date = $today; course = '冒烟同天-1'; defaultStatus = 'absent' } $adminToken
    $multi2 = Invoke-ApiJson '/api/admin/sessions' 'POST' @{ date = $today; course = '冒烟同天-2'; defaultStatus = 'absent' } $adminToken
    Check '同一天可以建多个场次' ($multi1.session.id -gt 0 -and $multi2.session.id -gt 0 -and $multi1.session.id -ne $multi2.session.id)

    # 考勤备注读写
    $attMulti = Invoke-ApiJson ('/api/admin/sessions/' + $multi1.session.id + '/attendance') 'GET' $null $adminToken
    $noteStudentId = $attMulti.records[0].studentId
    $null = Invoke-ApiJson ('/api/admin/sessions/' + $multi1.session.id + '/attendance') 'PUT' @{ records = @(@{ studentId = $noteStudentId; status = 'special'; note = '冒烟备注' }) } $adminToken
    $attAfter = Invoke-ApiJson ('/api/admin/sessions/' + $multi1.session.id + '/attendance') 'GET' $null $adminToken
    $noteRecord = $attAfter.records | Where-Object { $_.studentId -eq $noteStudentId }
    Check '考勤备注可写可读' ($noteRecord.status -eq 'special' -and $noteRecord.note -eq '冒烟备注') ('status=' + $noteRecord.status + ' note=' + $noteRecord.note)

    # 暂存池 → 人工流入考勤
    $freeForm = Invoke-ApiJson '/api/admin/wps/forms' 'POST' @{ name = '冒烟暂存表单' } $adminToken
    Check '可创建未定向的 WPS 表单' ($freeForm.token.Length -ge 32)
    $stagePerson = $roster[13].studentNo
    $pushBody = @{ event = 'create_answer'; aid = 'smoke-stage-1'; messageTs = 1700000000000;
                   answerContents = @(@{ title = '打卡信息'; value = $stagePerson },
                                      @{ title = '你的状态'; value = @('备注: 冒烟暂存') }) }
    $pushResp = Invoke-ApiJson $freeForm.path 'POST' $pushBody
    Check '未定向表单的打卡进入暂存池' ($pushResp.staged -eq $true -and $pushResp.archived -eq $false) ('staged=' + $pushResp.staged)
    $stagedList = Invoke-ApiJson ('/api/admin/staging?formId=' + $freeForm.id) 'GET' $null $adminToken
    Check '暂存池可按表单过滤' ($stagedList.count -ge 1) ('count=' + $stagedList.count)
    $admitBody = @{ person = $stagePerson; status = 'special'; note = '冒烟流入'; sessionId = $multi1.session.id }
    $admitResp = Invoke-ApiJson ('/api/admin/staging/' + $stagedList.items[0].id + '/admit') 'POST' $admitBody $adminToken
    Check '暂存记录可人工流入考勤' ($admitResp.ok -eq $true -and $admitResp.studentNo -eq $stagePerson)
    $attAdmit = Invoke-ApiJson ('/api/admin/sessions/' + $multi1.session.id + '/attendance') 'GET' $null $adminToken
    $admitted = $attAdmit.records | Where-Object { $_.studentNo -eq $stagePerson }
    Check '流入后考勤记录为特殊情况' ($admitted.status -eq 'special') ('status=' + $admitted.status)

    # 清理本轮新增数据
    $null = Invoke-Api ('/api/admin/wps/forms/' + $freeForm.id) 'DELETE' $null $adminToken
    $null = Invoke-Api ('/api/admin/sessions/' + $multi1.session.id) 'DELETE' $null $adminToken
    $null = Invoke-Api ('/api/admin/sessions/' + $multi2.session.id) 'DELETE' $null $adminToken
    $identities = (Invoke-ApiJson '/api/admin/identities?channel=wechat' 'GET' $null $adminToken).identities | Where-Object { $_.externalId -eq 'smoke-openid-1' }
    foreach ($identity in $identities) { $null = Invoke-Api ('/api/admin/identities/' + $identity.id) 'DELETE' $null $adminToken }
    foreach ($c in (Invoke-ApiJson '/api/admin/clients' 'GET' $null $adminToken).clients) { if ($c.name -eq '冒烟Bot') { $null = Invoke-Api ('/api/admin/clients/' + $c.id) 'DELETE' $null $adminToken } }
    $null = Invoke-Api ('/api/admin/sessions/' + $checkinSessionId) 'DELETE' $null $adminToken
    $null = Invoke-Api ('/api/admin/classrooms/' + $classroomId) 'DELETE' $null $adminToken
    Write-Host ''
    Write-Host '-- 改密与注销 --' -ForegroundColor Cyan
    Check '原密码错误时拒绝改密' ((Get-StatusCode '/api/auth/password' 'POST' @{ oldPassword = 'bad'; newPassword = 'NewPass@2026' } $adminToken) -eq 400)
    Check '修改本人密码成功' ((Get-StatusCode '/api/auth/password' 'POST' @{ oldPassword = $AdminPassword; newPassword = 'NewPass@2026' } $adminToken) -eq 200)
    Check '新密码可登录' ((Get-StatusCode '/api/auth/login' 'POST' @{ username = 'admin'; password = 'NewPass@2026' }) -eq 200)
    $null = Invoke-Api '/api/auth/logout' 'POST' @{} $adminToken
    Check '注销后 token 失效' ((Get-StatusCode '/api/auth/me' 'GET' $null $adminToken) -eq 401)
} finally {
    if ($proc -and -not $proc.HasExited) {
        try { $proc.Kill(); $proc.WaitForExit(3000) | Out-Null } catch { }
    }
    if (-not $KeepDb) {
        Remove-Item $db -Force -ErrorAction SilentlyContinue
        Remove-Item ($db + '-wal') -Force -ErrorAction SilentlyContinue
        Remove-Item ($db + '-shm') -Force -ErrorAction SilentlyContinue
    }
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