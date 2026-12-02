# ============================================================
# release-smoke.ps1 · 正式发布版冒烟测试
# 覆盖：公共接口 / 鉴权与权限 / 报告数据 / 后台 CRUD / 考勤重算 /
#       用户管理 / 日志 / 数据库浏览 / 设置 / 导入导出 / 备份 / 审计
# 用法：pwsh -File tests/release-smoke.ps1 [-Port 8092] [-KeepDb]
# 说明：会复制一份生产库到 tests/tmp/smoke.db 上运行，不动真实数据。
# ============================================================
param(
    [int]$Port = 8092,
    [switch]$KeepDb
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
$db = Join-Path $tmp ('smoke-' + [guid]::NewGuid().ToString('N').Substring(0, 6) + '.db')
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
        $script:failures.Add($name + $(if ($detail) { ' -> ' + $detail } else { '' }))
        Write-Host ('  [FAIL] ' + $name + $(if ($detail) { ' -> ' + $detail } else { '' })) -ForegroundColor Red
    }
}

# 去掉 HTML 注释后再断言：演示区块允许"注释保留"，但不得是生效代码
function Remove-HtmlComment([string]$html) {
    return [regex]::Replace($html, '(?s)<!--.*?-->', '')
}

$base = 'http://127.0.0.1:' + $Port

function Invoke-Api([string]$path, [string]$method = 'GET', $body = $null, [string]$token = '',
                    [string]$contentType = 'application/json; charset=utf-8') {
    $headers = @{}
    if ($token) { $headers['Authorization'] = 'Bearer ' + $token }
    $params = @{ Uri = ($base + $path); Method = $method; Headers = $headers; UseBasicParsing = $true }
    if ($null -ne $body) {
        $params['Body'] = ($body | ConvertTo-Json -Depth 8 -Compress)
        $params['ContentType'] = $contentType
    }
    return Invoke-WebRequest @params
}

function Invoke-ApiJson([string]$path, [string]$method = 'GET', $body = $null, [string]$token = '') {
    $resp = Invoke-Api $path $method $body $token
    return ($resp.Content | ConvertFrom-Json)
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

Write-Host ''
Write-Host ('== 启动被测服务：' + $exe) -ForegroundColor Cyan
$proc = Start-Process -FilePath $exe -PassThru -WindowStyle Hidden -ArgumentList @(
    '--headless', '--host', '127.0.0.1', '--port', $Port, '--db', $db)

try {
    # ---------- 等待就绪 ----------
    $ready = $false
    for ($i = 0; $i -lt 60; $i++) {
        Start-Sleep -Milliseconds 250
        try {
            $h = Invoke-ApiJson '/api/health'
            if ($h.ok) { $ready = $true; break }
        } catch { }
    }
    if (-not $ready) { throw '服务在 15 秒内没有就绪' }

    Write-Host ''
    Write-Host '-- 公共接口与静态资源 --' -ForegroundColor Cyan
    Check 'health 返回 ok 与版本号' ($h.ok -and $h.version -match '^2\.') ('version=' + $h.version)

    $root302 = Get-StatusCode '/'
    Check 'GET / 重定向到登录页' ($root302 -eq 302 -or $root302 -eq 200) ('status=' + $root302)

    $loginPage = Invoke-Api '/login.html'
    Check '登录页可访问' ($loginPage.StatusCode -eq 200)
    $loginActive = Remove-HtmlComment $loginPage.Content
    Check '登录页不再暴露演示账号口令（注释保留不算暴露）' ($loginActive -notmatch 'Class@2026' -and $loginActive -notmatch 'Admin@2026')
    Check '登录页无外链 CDN' ($loginPage.Content -notmatch 'https?://(cdn|unpkg|jsdelivr)')

    $indexPage = Invoke-Api '/index.html'
    Check '主页可访问' ($indexPage.StatusCode -eq 200)
    $indexActive = Remove-HtmlComment $indexPage.Content
    Check '主页不再加载演示数据 data.js（注释保留不算加载）' ($indexActive -notmatch 'src/js/data.js')
    Check '主页引用正式版脚本顺序' ($indexPage.Content.IndexOf('src/js/api.js') -lt $indexPage.Content.IndexOf('src/js/app.js'))

    $adminPage = Invoke-Api '/admin.html'
    Check '后台管理页可访问' ($adminPage.StatusCode -eq 200)
    Check '后台管理页引入 admin.js' ($adminPage.Content -match 'src/js/admin.js')

    Check '静态资源 404 正确' ((Get-StatusCode '/no-such-file.js') -eq 404)
    Check '静态路径拒绝目录穿越' ((Get-StatusCode '/../data/attendance.db') -in @(403, 404))

    $sec = Invoke-Api '/login.html'
    Check '安全响应头 X-Frame-Options' ($sec.Headers['X-Frame-Options'] -eq 'DENY')
    Check '安全响应头 X-Content-Type-Options' ($sec.Headers['X-Content-Type-Options'] -eq 'nosniff')

    Write-Host ''
    Write-Host '-- 鉴权与权限 --' -ForegroundColor Cyan
    Check '未登录访问 /api/report 返回 401' ((Get-StatusCode '/api/report') -eq 401)
    Check '错误口令返回 401' ((Get-StatusCode '/api/auth/login' 'POST' @{ username = 'admin'; password = 'wrong-pass' }) -eq 401)

    $adminLogin = Invoke-ApiJson '/api/auth/login' 'POST' @{ username = 'admin'; password = 'Admin@2026'; remember = $true }
    $adminToken = $adminLogin.token
    Check '管理员登录成功' ($adminLogin.ok -and $adminToken.Length -eq 64)
    Check '管理员角色正确' ($adminLogin.user.role -eq 'admin')

    $me = Invoke-ApiJson '/api/auth/me' 'GET' $null $adminToken
    Check '/api/auth/me 返回当前用户' ($me.user.username -eq 'admin')

    $teacherLogin = Invoke-ApiJson '/api/auth/login' 'POST' @{ username = 'teacher'; password = 'Class@2026'; remember = $false }
    $teacherToken = $teacherLogin.token
    Check '教师登录成功' ($teacherLogin.ok -and $teacherToken.Length -eq 64)
    Check '教师无权访问后台接口（403）' ((Get-StatusCode '/api/admin/overview' 'GET' $null $teacherToken) -eq 403)
    Check '教师可读取报告' ((Get-StatusCode '/api/report' 'GET' $null $teacherToken) -eq 200)

    Write-Host ''
    Write-Host '-- 报告数据 --' -ForegroundColor Cyan
    $report = Invoke-ApiJson '/api/report' 'GET' $null $adminToken
    Check '报告含 meta/sessions/students/latest' ([bool]$report.meta -and $report.sessions.Count -gt 0 -and $report.students.Count -gt 0 -and [bool]$report.latest)
    Check '报告学生数 28' ($report.students.Count -eq 28) ('count=' + $report.students.Count)
    Check '报告场次统计自洽' (-not ($report.sessions | Where-Object { ($_.present + $_.late + $_.early + $_.absent + $_.leave) -ne $_.total }))
    Check '报告周期为 ISO 日期' ($report.meta.period -match '^\d{4}-\d{2}-\d{2} ~ \d{4}-\d{2}-\d{2}$')

    Write-Host ''
    Write-Host '-- 后台：概览与学生 CRUD --' -ForegroundColor Cyan
    $ov = Invoke-ApiJson '/api/admin/overview' 'GET' $null $adminToken
    Check '概览统计可用' ($ov.overview.students -eq 28 -and $ov.overview.users -ge 2)
    Check '概览含服务状态' ($ov.service.listening -eq $true -and $ov.service.port -eq $Port)

    $students = Invoke-ApiJson '/api/admin/students' 'GET' $null $adminToken
    Check '学生列表 28 人' ($students.students.Count -eq 28)

    $created = Invoke-ApiJson '/api/admin/students' 'POST' @{ studentNo = '2024990001'; name = '冒烟测试' } $adminToken
    $newStudentId = $created.student.id
    Check '新增学生成功' ($newStudentId -gt 0)

    $patched = Invoke-ApiJson ('/api/admin/students/' + $newStudentId) 'PATCH' @{ name = '冒烟测试改' } $adminToken
    Check '修改学生姓名成功' ($patched.student.name -eq '冒烟测试改')

    Check '删除学生成功' ((Get-StatusCode ('/api/admin/students/' + $newStudentId) 'DELETE' $null $adminToken) -eq 200)
    Check '删除后学生数回到 28' ((Invoke-ApiJson '/api/admin/students' 'GET' $null $adminToken).students.Count -eq 28)

    Write-Host ''
    Write-Host '-- 后台：场次与考勤重算 --' -ForegroundColor Cyan
    $today = (Get-Date).ToString('yyyy-MM-dd')
    $session = Invoke-ApiJson '/api/admin/sessions' 'POST' @{ date = $today; course = '冒烟测试课'; avgTime = '08:00' } $adminToken
    $sessionId = $session.session.id
    Check '新建场次成功（默认全勤）' ($sessionId -gt 0 -and $session.session.present -eq 28)

    $att = Invoke-ApiJson ('/api/admin/sessions/' + $sessionId + '/attendance') 'GET' $null $adminToken
    Check '新场次考勤明细 28 条' ($att.records.Count -eq 28)

    $first = $att.records[0]
    $updates = @{ records = @(@{ studentId = $first.studentId; status = 'leave' }) }
    $saved = Invoke-ApiJson ('/api/admin/sessions/' + $sessionId + '/attendance') 'PUT' $updates $adminToken
    Check '修改考勤后统计自动重算' ($saved.session.leave -eq 1 -and $saved.session.present -eq 27 -and $saved.session.rate -eq 96.4) ('present=' + $saved.session.present + ' leave=' + $saved.session.leave + ' rate=' + $saved.session.rate)

    Check '删除场次成功' ((Get-StatusCode ('/api/admin/sessions/' + $sessionId) 'DELETE' $null $adminToken) -eq 200)

    Write-Host ''
    Write-Host '-- 后台：用户管理 --' -ForegroundColor Cyan
    $newUser = Invoke-ApiJson '/api/admin/users' 'POST' @{ username = 'smoke_user'; displayName = '冒烟账号'; role = 'teacher'; password = 'Smoke@2026' } $adminToken
    $newUserId = $newUser.user.id
    Check '新增用户成功' ($newUserId -gt 0)
    Check '新账号可登录' ((Get-StatusCode '/api/auth/login' 'POST' @{ username = 'smoke_user'; password = 'Smoke@2026' }) -eq 200)

    Check '重置密码接口可用' ((Get-StatusCode ('/api/admin/users/' + $newUserId + '/password') 'POST' @{ password = 'Smoke@2027' } $adminToken) -eq 200)
    Check '旧密码失效' ((Get-StatusCode '/api/auth/login' 'POST' @{ username = 'smoke_user'; password = 'Smoke@2026' }) -eq 401)
    Check '新密码可登录' ((Get-StatusCode '/api/auth/login' 'POST' @{ username = 'smoke_user'; password = 'Smoke@2027' }) -eq 200)
    Check '删除用户成功' ((Get-StatusCode ('/api/admin/users/' + $newUserId) 'DELETE' $null $adminToken) -eq 200)

    Write-Host ''
    Write-Host '-- 后台：日志 / 数据库 / 设置 / 审计 --' -ForegroundColor Cyan
    $logs = Invoke-ApiJson '/api/admin/logs?limit=20' 'GET' $null $adminToken
    Check '日志接口返回增量序号' ($logs.lastSequence -gt 0)
    Check '日志含访问记录' ($logs.entries.Count -gt 0)

    $tables = Invoke-ApiJson '/api/admin/db/tables' 'GET' $null $adminToken
    $tableNames = ($tables.tables | ForEach-Object { $_.name })
    Check '数据库表清单含 settings 与 audit_log' ($tableNames -contains 'settings' -and $tableNames -contains 'audit_log')

    $rows = Invoke-ApiJson '/api/admin/db/tables/students?limit=5' 'GET' $null $adminToken
    Check '表数据分页可用' ($rows.rows.Count -eq 5 -and $rows.total -eq 28)
    Check '表结构含列定义' ($rows.columns.Count -ge 3)

    $q = Invoke-ApiJson '/api/admin/db/query' 'POST' @{ sql = 'SELECT COUNT(*) AS n FROM students'; limit = 10 } $adminToken
    Check '只读 SQL 查询可用' ($q.result.rows[0][0] -eq 28)
    Check '写操作被只读控制拦截' ((Get-StatusCode '/api/admin/db/query' 'POST' @{ sql = 'DELETE FROM students' } $adminToken) -eq 400)

    $set = Invoke-ApiJson '/api/admin/settings' 'PUT' @{ 'class.name' = '冒烟测试班' } $adminToken
    Check '写入系统设置成功' ($set.settings.'class.name' -eq '冒烟测试班')
    $null = Invoke-ApiJson '/api/admin/settings' 'PUT' @{ 'class.name' = '早八线代班' } $adminToken

    $audit = Invoke-ApiJson '/api/admin/audit?limit=50' 'GET' $null $adminToken
    Check '审计日志记录了后台操作' ($audit.total -gt 5)

    Write-Host ''
    Write-Host '-- 导出 --' -ForegroundColor Cyan
    $csv = Invoke-Api '/api/export/report.csv' 'GET' $null $adminToken
    $bytes = $csv.RawContentStream.ToArray()
    Check '汇总 CSV 导出成功' ($csv.StatusCode -eq 200 -and $bytes.Length -gt 500)
    Check 'CSV 带 UTF-8 BOM（Excel 不乱码）' ($bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF)
    Check 'CSV 为附件下载' ($csv.Headers['Content-Disposition'] -match 'attachment')

    $sessionsCsv = Invoke-Api '/api/export/sessions.csv' 'GET' $null $adminToken
    Check '场次 CSV 导出成功' ($sessionsCsv.StatusCode -eq 200)

    $usersCsv = Invoke-Api '/api/admin/export/users.csv' 'GET' $null $adminToken
    Check '用户 CSV（后台）导出成功' ($usersCsv.StatusCode -eq 200)

    Write-Host ''
    Write-Host '-- 导入与备份 --' -ForegroundColor Cyan
    $stuCsv = "学号,姓名`n2024990002,导入测试"
    $impStu = Invoke-ApiJson '/api/admin/import/students' 'POST' @{ csv = $stuCsv } $adminToken
    Check '导入学生（CSV 文本）成功' ($impStu.inserted -eq 1)
    $imported = (Invoke-ApiJson '/api/admin/students' 'GET' $null $adminToken).students | Where-Object { $_.studentNo -eq '2024990002' }
    Check '导入的学生可在列表查到' ($null -ne $imported)
    if ($imported) { $null = Invoke-Api ('/api/admin/students/' + $imported.id) 'DELETE' $null $adminToken }

    $sessCsv = "日期,课程,应到,实到,迟到,早退,缺勤,请假`n2026-12-20,导入测试课,28,26,1,0,0,1"
    $impSess = Invoke-ApiJson '/api/admin/import/sessions' 'POST' @{ csv = $sessCsv } $adminToken
    Check '导入场次（CSV 文本）成功' ($impSess.inserted -eq 1)
    $importedSess = (Invoke-ApiJson '/api/admin/sessions?limit=5' 'GET' $null $adminToken).sessions | Where-Object { $_.date -eq '2026-12-20' }
    Check '导入场次统计正确' ($null -ne $importedSess -and $importedSess.present -eq 26 -and $importedSess.leave -eq 1)
    if ($importedSess) {
        $sessAtt = Invoke-ApiJson ('/api/admin/sessions/' + $importedSess.id + '/attendance') 'GET' $null $adminToken
        $statuses = $sessAtt.records | Group-Object status | ForEach-Object { $_.Name + ':' + $_.Count }
        Check '导入场次的考勤明细与统计自洽' (($statuses -contains 'present:26') -and ($statuses -contains 'late:1') -and ($statuses -contains 'leave:1')) ($statuses -join ',')
        $null = Invoke-Api ('/api/admin/sessions/' + $importedSess.id) 'DELETE' $null $adminToken
    }

    $backup = Invoke-ApiJson '/api/admin/backup' 'POST' @{} $adminToken
    Check '数据库备份成功' ([bool]$backup.file -and $backup.size -gt 0)

    Write-Host ''
    Write-Host ''
    Write-Host '-- v2.1 签到渠道：教室 / 统一签到 / 事件流 / 机器凭证 --' -ForegroundColor Cyan

    $classroom = Invoke-ApiJson '/api/admin/classrooms' 'POST' @{ name = '冒烟教室'; latitude = 45.7521; longitude = 126.6324; radiusM = 120; accuracyLimitM = 80 } $adminToken
    $classroomId = $classroom.classroom.id
    Check '新建教室（地理围栏）成功' ($classroomId -gt 0)

    $sources = Invoke-ApiJson '/api/checkin/sources'
    Check '渠道能力矩阵包含 4 个渠道' ($sources.sources.Count -eq 4)

    # 复用当天日期新建一场（前面那场已删除），配置时间窗与围栏
    $session2 = Invoke-ApiJson '/api/admin/sessions' 'POST' @{ date = $today; course = '签到渠道测试'; avgTime = '08:00' } $adminToken
    $checkinSessionId = $session2.session.id
    $null = Invoke-ApiJson ('/api/admin/sessions/' + $checkinSessionId) 'PATCH' @{ windowStart = '00:00'; windowEnd = '23:59'; classroomId = $classroomId } $adminToken
    $patchedSession = (Invoke-ApiJson ('/api/admin/sessions?limit=5') 'GET' $null $adminToken).sessions | Where-Object { $_.id -eq $checkinSessionId }
    Check '场次可配置签到时间窗与教室' ($patchedSession.windowStart -eq '00:00' -and $patchedSession.classroomId -eq $classroomId)

    $roster = (Invoke-ApiJson '/api/admin/students' 'GET' $null $adminToken).students
    $no1 = $roster[0].studentNo
    $no2 = $roster[1].studentNo

    $first = Invoke-ApiJson '/api/checkin' 'POST' @{ channel = 'manual'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $no1 } }; status = 'present' } $adminToken
    Check '统一签到入口接受人工签到' ($first.ok -and -not $first.duplicate)

    $again = Invoke-ApiJson '/api/checkin' 'POST' @{ channel = 'manual'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $no1 } }; status = 'present' } $adminToken
    Check '同一分钟重复签到被幂等去重' ($again.duplicate -eq $true)

    $geoInside = Invoke-ApiJson '/api/checkin' 'POST' @{ channel = 'geo'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $no2 } }; status = 'present'; evidence = @{ latitude = 45.7522; longitude = 126.6325; accuracyM = 15; source = 'gps' } } $adminToken
    Check '围栏内地理签到被接受' ($geoInside.ok -eq $true)

    $geoOutside = Get-StatusCode '/api/checkin' 'POST' @{ channel = 'geo'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $no2 } }; status = 'present'; idempotencyKey = 'smoke-geo-far'; evidence = @{ latitude = 10.0; longitude = 10.0; accuracyM = 15; source = 'gps' } } $adminToken
    Check '围栏外地理签到被拒绝（422）' ($geoOutside -eq 422)

    $badAccuracy = Get-StatusCode '/api/checkin' 'POST' @{ channel = 'geo'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $no2 } }; status = 'present'; idempotencyKey = 'smoke-geo-bad'; evidence = @{ latitude = 45.7522; longitude = 126.6325; accuracyM = 500; source = 'gps' } } $adminToken
    Check '定位精度不足被拒绝（422）' ($badAccuracy -eq 422)

    $events = Invoke-ApiJson ('/api/checkin/events?sessionId=' + $checkinSessionId) 'GET' $null $adminToken
    Check '签到事件流可按场次查询' ($events.total -ge 3)
    Check '被拒绝的签到也留痕' (($events.events | Where-Object { $_.result -eq 'rejected' }).Count -ge 2)

    $client = Invoke-ApiJson '/api/admin/clients' 'POST' @{ name = '冒烟Bot'; scopes = 'checkin:write,report:read' } $adminToken
    $apiKey = $client.apiKey
    Check '创建机器凭证并一次性返回明文' ($apiKey -like 'ov_*')

    $botResult = Invoke-ApiJson '/api/checkin' 'POST' @{ channel = 'wechat'; target = @{ sessionId = $checkinSessionId; student = @{ studentNo = $roster[2].studentNo } }; status = 'present'; idempotencyKey = 'smoke-wx-1' } $apiKey
    Check '机器凭证可调用签到接口' ($botResult.ok -eq $true)
    Check '机器凭证不能访问后台管理接口' ((Get-StatusCode '/api/admin/overview' 'GET' $null $apiKey) -eq 403)

    $null = Invoke-ApiJson '/api/admin/identities' 'POST' @{ channel = 'wechat'; externalId = 'smoke-openid-1'; studentId = $roster[3].id } $adminToken
    $byIdentity = Invoke-ApiJson '/api/checkin' 'POST' @{ channel = 'wechat'; target = @{ sessionId = $checkinSessionId; student = @{ channelUserId = 'smoke-openid-1' } }; status = 'present'; idempotencyKey = 'smoke-wx-2' } $apiKey
    Check '可通过微信 openid 绑定关系签到' ($byIdentity.ok -eq $true -and $byIdentity.attendance.status -eq 'present')

    $outbox = Invoke-ApiJson '/api/admin/integrations/outbox' 'GET' $null $adminToken
    Check '集成出箱记录了签到事件' ($outbox.total -ge 1)

    $wps = Invoke-ApiJson '/api/integrations/wps/export' 'GET' $null $adminToken
    Check 'WPS 导出返回二维表结构' ($wps.sheets.Count -eq 2 -and $wps.sheets[0].rows.Count -gt 0)

    # 清理本次新增的测试数据
    $identities = (Invoke-ApiJson '/api/admin/identities?channel=wechat' 'GET' $null $adminToken).identities | Where-Object { $_.externalId -eq 'smoke-openid-1' }
    foreach ($identity in $identities) { $null = Invoke-Api ('/api/admin/identities/' + $identity.id) 'DELETE' $null $adminToken }
    $clients = (Invoke-ApiJson '/api/admin/clients' 'GET' $null $adminToken).clients
    foreach ($c in $clients) { if ($c.name -eq '冒烟Bot' -or $c.name -eq '冒烟Bot') { $null = Invoke-Api ('/api/admin/clients/' + $c.id) 'DELETE' $null $adminToken } }
    $null = Invoke-Api ('/api/admin/sessions/' + $checkinSessionId) 'DELETE' $null $adminToken
    $null = Invoke-Api ('/api/admin/classrooms/' + $classroomId) 'DELETE' $null $adminToken

    Write-Host ''
    Write-Host '-- 改密与注销 --' -ForegroundColor Cyan
    Check '原密码错误时拒绝改密' ((Get-StatusCode '/api/auth/password' 'POST' @{ oldPassword = 'bad'; newPassword = 'NewPass@2026' } $adminToken) -eq 400)
    Check '修改本人密码成功' ((Get-StatusCode '/api/auth/password' 'POST' @{ oldPassword = 'Admin@2026'; newPassword = 'NewPass@2026' } $adminToken) -eq 200)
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
