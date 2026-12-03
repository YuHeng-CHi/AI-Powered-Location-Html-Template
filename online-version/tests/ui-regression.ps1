# ============================================================
# tests/ui-regression.ps1 · 前端 UI 回归（浏览器真跑）
# ------------------------------------------------------------
# 流程：复制临时数据库 → 起 app 模式服务 → 起无头 Edge →
#       跑 tests/ui-regression.mjs（欢迎页/报告页/后台 11 视图）→ 清理
# 任何 JS 异常、控制台 error、必需元素缺失都会返回非零退出码。
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File tests/ui-regression.ps1
#   powershell -ExecutionPolicy Bypass -File tests/ui-regression.ps1 -Port 8700 -CdpPort 9700
# ============================================================
param(
    [int]$Port = 8710,
    [int]$CdpPort = 9710,
    [string]$AdminPassword = 'Cmhmc233.'
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$exe = Join-Path $root "build\attendance_server.exe"
if (-not (Test-Path $exe)) { throw "找不到可执行文件：$exe（请先构建）" }

# 1) 准备临时数据库（复制真实库，避免污染）
$tmpDir = Join-Path $root "tests\tmp"
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null
$tmpDb = Join-Path $tmpDir "ui-regression.db"
Copy-Item (Join-Path $root "data\attendance.db") $tmpDb -Force
foreach ($suffix in @("-wal", "-shm")) {
    $src = Join-Path $root ("data\attendance.db" + $suffix)
    if (Test-Path $src) { Copy-Item $src ($tmpDb + $suffix) -Force }
}

$server = $null
$edge = $null
$profileDir = Join-Path $env:TEMP ("dsh-ui-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
$nodeExit = 1

try {
    # 2) 起服务（app 模式，临时库）
    $env:PATH = "D:\AAA_Software\Qt6\6.12.0\msvc2022_64\bin;" + $env:PATH
    $server = Start-Process -FilePath $exe -ArgumentList @(
        "--headless", "--host", "127.0.0.1", "--port", "$Port", "--db", $tmpDb, "--site-mode", "app"
    ) -PassThru -WindowStyle Hidden

    $ready = $false
    for ($i = 0; $i -lt 25; $i++) {
        Start-Sleep -Milliseconds 600
        try {
            $health = Invoke-RestMethod ("http://127.0.0.1:$Port/api/health") -TimeoutSec 2
            if ($health.ok) { $ready = $true; break }
        } catch { }
    }
    if (-not $ready) { throw "服务在 15 秒内没有就绪（端口 $Port）" }

    # 3) 临时库里关掉访问口令，让报告页可直接访问（不影响真实库）
    $login = Invoke-RestMethod ("http://127.0.0.1:$Port/api/auth/login") -Method Post `
        -ContentType "application/json; charset=utf-8" `
        -Body (@{ username = "admin"; password = $AdminPassword } | ConvertTo-Json)
    $token = $login.token
    if (-not $token) { $token = $login.data.token }
    $headers = @{ Authorization = "Bearer $token" }
    $null = Invoke-RestMethod ("http://127.0.0.1:$Port/api/admin/settings") -Method Put `
        -Headers $headers -ContentType "application/json; charset=utf-8" `
        -Body (@{ "site.accessCode" = "" } | ConvertTo-Json)

    # 3.5) 造一条「未定向表单」的打卡，让暂存池有数据可测「流入考勤」弹窗
    $studentsResp = Invoke-RestMethod ("http://127.0.0.1:$Port/api/auth/students") -TimeoutSec 5
    $studentList = if ($studentsResp.data) { $studentsResp.data.students } else { $studentsResp.students }
    $seedStudentNo = $studentList[0].studentNo
    $seedFormResp = Invoke-RestMethod ("http://127.0.0.1:$Port/api/admin/wps/forms") -Method Post `
        -Headers $headers -ContentType "application/json; charset=utf-8" `
        -Body (@{ name = "UI回归暂存" } | ConvertTo-Json)
    # 接口走协议包络：优先取 data，兼容旧平铺
    $seedForm = if ($seedFormResp.data) { $seedFormResp.data } else { $seedFormResp }
    $seedPush = @{
        event = "create_answer"; aid = "ui-stage-1"; messageTs = 1700000000000
        answerContents = @(
            @{ title = "打卡信息"; value = $seedStudentNo },
            @{ title = "你的状态"; value = @("备注: UI回归暂存") }
        )
    } | ConvertTo-Json -Depth 6
    try {
        $null = Invoke-RestMethod ("http://127.0.0.1:$Port" + $seedForm.path) -Method Post `
            -ContentType "application/json; charset=utf-8" -Body $seedPush -TimeoutSec 5
        Write-Host ("  已造暂存数据：表单 #" + $seedForm.id + "，学生 " + $seedStudentNo) -ForegroundColor DarkGray
    } catch {
        Write-Host ("  造暂存数据失败（跳过流入测试）：" + $_.Exception.Message) -ForegroundColor Yellow
    }

    # 4) 起无头 Edge
    $edgePath = "C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
    if (-not (Test-Path $edgePath)) { $edgePath = "C:\Program Files\Microsoft\Edge\Application\msedge.exe" }
    if (-not (Test-Path $edgePath)) { throw "找不到 Edge：$edgePath" }
    $edge = Start-Process -FilePath $edgePath -ArgumentList @(
        "--headless=new", "--remote-debugging-port=$CdpPort", "--disable-gpu",
        "--disable-extensions", "--user-data-dir=$profileDir", "--no-first-run", "about:blank"
    ) -PassThru -WindowStyle Hidden
    Start-Sleep -Seconds 4

    # 5) 跑 UI 回归
    & node (Join-Path $PSScriptRoot "ui-regression.mjs") `
        --cdp-port $CdpPort --base "http://127.0.0.1:$Port" `
        --username "admin" --password $AdminPassword `
        --out-dir (Join-Path $root "tests\screenshots\ui") `
        --report (Join-Path $tmpDir "ui-regression-report.json")
    $nodeExit = $LASTEXITCODE

    # 6) 按钮动作级检查（保存/搜索/批量标状态，写的都是临时库）
    if ($nodeExit -eq 0) {
        Write-Host ""
        Write-Host "→ 按钮动作检查" -ForegroundColor Cyan
        & node (Join-Path $PSScriptRoot "ui-actions.mjs") `
            --cdp-port $CdpPort --base "http://127.0.0.1:$Port" `
            --username "admin" --password $AdminPassword `
            --report (Join-Path $root "tests\tmp\ui-actions-report.json")
        $nodeExit = $LASTEXITCODE
    }
}
finally {
    # 只关闭本脚本启动的 Edge 进程树，绝不动用户自己开着的浏览器
    if ($edge) {
        try { & taskkill /PID $edge.Id /T /F *> $null } catch { }
        try { Stop-Process -Id $edge.Id -Force -ErrorAction SilentlyContinue } catch { }
    }
    Remove-Item -Recurse -Force $profileDir -ErrorAction SilentlyContinue
    if ($server) { try { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue } catch { } }
    foreach ($f in @($tmpDb, ($tmpDb + "-wal"), ($tmpDb + "-shm"))) {
        Remove-Item $f -Force -ErrorAction SilentlyContinue
    }
    # 恢复服务端环境（停止测试进程后再由调用方启动正式服务）
}

if ($nodeExit -ne 0) {
    Write-Host "UI 回归失败（退出码 $nodeExit），报告：tests\tmp\ui-regression-report.json" -ForegroundColor Red
    exit $nodeExit
}
Write-Host "UI 回归通过：欢迎页 / 报告页 / 后台 11 个视图 / 按钮动作" -ForegroundColor Green
exit 0
