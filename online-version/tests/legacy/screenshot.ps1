#Requires -Version 5.1
<#
.SYNOPSIS
    课堂签到小助手 · 联网版 —— 截图验收脚本（Edge headless + CDP）。
.DESCRIPTION
    自动完成：
    1. 准备服务：优先启动已构建的 attendance_server（临时数据库 + 空闲端口）；也可用 -BaseUrl 指向
       已启动服务，或 -StaticOnly 使用临时 Node 静态服务器（此时只能截登录页，主页已登录截图会跳过）。
    2. 用 Edge headless 截 login.html：桌面 1440x900、手机 390x844，输出到 tests/screenshots/。
    3. 用 Node + Chrome DevTools Protocol（tests/cdp-shot.mjs，零第三方依赖）在登录页调用
       /api/auth/login 注入 token 到 localStorage，然后截 index.html 桌面 / 手机两种视口，
       并采集 UI 验收信息：横向溢出、顶栏用户名 / 角色、接口错误横幅、控制台 JS 错误、网络错误。
    4. 逐项 PASS / FAIL / WARN 汇总，结果写入 .dsh-tmp/qa/screenshot-results.txt。
    本机只有 Windows PowerShell 5.1，脚本使用 .NET HttpClient（能力等价于 Invoke-WebRequest）。

.PARAMETER Port
    自启动服务的监听端口，默认 18081；被占用时自动改用随机空闲端口。
.PARAMETER BuildDir / ExePath / WebRoot / QtDir
    与 tests/e2e.ps1 相同：默认 build / web，Qt 默认 D:\AAA_Software\Qt\6.12.0\msvc2022_64。
.PARAMETER DbPath
    截图用临时数据库，默认 <仓库根>/.dsh-tmp/qa/screenshot.db（每次运行前删除）。
.PARAMETER BaseUrl
    外部服务模式：对已启动的服务截图（不启动 / 不终止进程）。
.PARAMETER OutDir
    截图输出目录，默认 online-version/tests/screenshots。
.PARAMETER EdgePath
    Edge 可执行文件；默认自动查找常见安装路径。
.PARAMETER EdgeDebugPort
    CDP 调试端口，默认 19222。
.PARAMETER StaticOnly
    不启动后端，使用临时 Node 静态服务器（仅截登录页；无 API 时主页为离线兜底渲染，不作验收）。
.PARAMETER SkipIndexShot
    跳过已登录主页截图（只截登录页）。
.PARAMETER KeepProfile
    保留 Edge 临时浏览器 profile（调试用，默认删除）。

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File tests\screenshot.ps1
    powershell -ExecutionPolicy Bypass -File tests\screenshot.ps1 -BaseUrl http://127.0.0.1:8080
    powershell -ExecutionPolicy Bypass -File tests\screenshot.ps1 -StaticOnly
#>
[CmdletBinding()]
param(
    [int]$Port = 18081,
    [string]$BuildDir = 'build',
    [string]$ExePath = '',
    [string]$WebRoot = '',
    [string]$QtDir = 'D:\AAA_Software\Qt\6.12.0\msvc2022_64',
    [string]$DbPath = '',
    [string]$BaseUrl = '',
    [string]$OutDir = '',
    [string]$EdgePath = '',
    [int]$EdgeDebugPort = 19222,
    [switch]$StaticOnly,
    [switch]$SkipIndexShot,
    [switch]$KeepProfile,
    [int]$StartupTimeoutSec = 40
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
try { [System.Net.ServicePointManager]::DefaultConnectionLimit = 16 } catch { }
Add-Type -AssemblyName System.Net.Http
Add-Type -AssemblyName System.Drawing

# ----------------------------------------------------------------------------
# 0. 路径与全局状态
# ----------------------------------------------------------------------------
$script:TestsDir = $PSScriptRoot
$script:Root = Split-Path -Parent $PSScriptRoot
$script:RepoRoot = Split-Path -Parent $script:Root
$script:QaDir = Join-Path $script:RepoRoot '.dsh-tmp\qa'
$script:TmpScreenshots = Join-Path $script:QaDir 'screenshots-tmp'
$script:StaticServerLog = Join-Path $script:QaDir 'static-server.log'
$script:StaticServerErrLog = Join-Path $script:QaDir 'static-server-err.log'
$script:ServerLog = Join-Path $script:QaDir 'screenshot-server-stdout.log'
$script:ServerErrLog = Join-Path $script:QaDir 'screenshot-server-stderr.log'

if (-not $WebRoot) { $WebRoot = Join-Path $script:Root 'web' }
if (-not $ExePath) { $ExePath = Join-Path $script:Root (Join-Path $BuildDir 'attendance_server.exe') }
if (-not $DbPath) { $DbPath = Join-Path $script:QaDir 'screenshot.db' }
if (-not $OutDir) { $OutDir = Join-Path $script:TestsDir 'screenshots' }
$WebRoot = [System.IO.Path]::GetFullPath($WebRoot)
$ExePath = [System.IO.Path]::GetFullPath($ExePath)
$DbPath = [System.IO.Path]::GetFullPath($DbPath)
$OutDir = [System.IO.Path]::GetFullPath($OutDir)

$script:Results = New-Object System.Collections.ArrayList
$script:Pass = 0
$script:Fail = 0
$script:Warn = 0
$script:StartedAt = Get-Date
$script:Edge = ''
$script:Base = ''
$script:ServerMode = ''
$script:OwnServer = $false
$script:ServerProcess = $null
$script:StaticProcess = $null
$script:HttpClient = $null

# ----------------------------------------------------------------------------
# 1. 结果记录 / 断言
# ----------------------------------------------------------------------------
function Write-Section {
    param([string]$Title)
    Write-Host ''
    Write-Host ('--- ' + $Title + ' ---') -ForegroundColor Cyan
}

function Add-Result {
    param([string]$Name, [string]$Status, [string]$Detail = '')
    if ($Status -eq 'PASS') { $script:Pass++; $line = '[PASS] ' + $Name; Write-Host $line -ForegroundColor Green }
    elseif ($Status -eq 'WARN') { $script:Warn++; $line = '[WARN] ' + $Name; if ($Detail) { $line += ' -> ' + $Detail }; Write-Host $line -ForegroundColor Yellow }
    else { $script:Fail++; $line = '[FAIL] ' + $Name; if ($Detail) { $line += ' -> ' + $Detail }; Write-Host $line -ForegroundColor Red }
    [void]$script:Results.Add([pscustomobject]@{ Name = $Name; Status = $Status; Detail = $Detail })
}

function Check {
    param([string]$Name, [bool]$Ok, [string]$Detail = '', [switch]$WarnOnly)
    if ($Ok) { Add-Result -Name $Name -Status 'PASS' }
    elseif ($WarnOnly) { Add-Result -Name $Name -Status 'WARN' -Detail $Detail }
    else { Add-Result -Name $Name -Status 'FAIL' -Detail $Detail }
}

function Get-LogTail {
    param([string]$Path, [int]$Lines = 15)
    if (-not (Test-Path $Path)) { return '(无日志文件)' }
    try { return ((Get-Content -Path $Path -Tail $Lines -ErrorAction Stop) -join [Environment]::NewLine) } catch { return '(读取日志失败)' }
}

# ----------------------------------------------------------------------------
# 2. 通用 HTTP / 进程 / Edge 工具
# ----------------------------------------------------------------------------
function New-HttpClient {
    $handler = [System.Net.Http.HttpClientHandler]::new()
    $handler.AllowAutoRedirect = $false
    $client = [System.Net.Http.HttpClient]::new($handler)
    $client.Timeout = [TimeSpan]::FromSeconds(15)
    return $client
}

function Invoke-AbsoluteGet {
    param([string]$Url)
    if (-not $script:HttpClient) { $script:HttpClient = New-HttpClient }
    $request = [System.Net.Http.HttpRequestMessage]::new([System.Net.Http.HttpMethod]::Get, $Url)
    $response = $null
    try {
        $response = $script:HttpClient.SendAsync($request).GetAwaiter().GetResult()
        if ($null -eq $response.Content) { $bytes = [byte[]]@() }
        else { $bytes = $response.Content.ReadAsByteArrayAsync().GetAwaiter().GetResult() }
        return [pscustomobject]@{ Status = [int]$response.StatusCode; Text = [System.Text.Encoding]::UTF8.GetString($bytes) }
    } catch {
        return [pscustomobject]@{ Status = 0; Text = '' }
    } finally {
        if ($null -ne $response) { $response.Dispose() }
        $request.Dispose()
    }
}

function Find-FreePort {
    param([int]$Preferred)
    try {
        $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $Preferred)
        $listener.Start()
        $listener.Stop()
        return $Preferred
    } catch {
        $fallback = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
        $fallback.Start()
        $freePort = ([System.Net.IPEndPoint]$fallback.LocalEndpoint).Port
        $fallback.Stop()
        return $freePort
    }
}

function Find-Edge {
    if ($EdgePath) {
        if (-not (Test-Path $EdgePath)) { throw ("指定的 Edge 不存在：{0}" -f $EdgePath) }
        return $EdgePath
    }
    $candidates = @(
        'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe',
        'C:\Program Files\Microsoft\Edge\Application\msedge.exe',
        (Join-Path $env:LOCALAPPDATA 'Microsoft\Edge\Application\msedge.exe'),
        'C:\Program Files\Google\Chrome\Application\chrome.exe',
        'C:\Program Files (x86)\Google\Chrome\Application\chrome.exe'
    )
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path $candidate)) { return $candidate }
    }
    throw '未找到 Edge / Chrome，请用 -EdgePath 指定浏览器可执行文件。'
}

function Get-ImageSize {
    param([string]$Path)
    $image = [System.Drawing.Image]::FromFile($Path)
    try {
        return [pscustomobject]@{ Width = $image.Width; Height = $image.Height }
    } finally {
        $image.Dispose()
    }
}

function Wait-HttpReady {
    param([string]$Url, [int]$TimeoutSec)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        $result = Invoke-AbsoluteGet -Url $Url
        if ($result.Status -ge 200 -and $result.Status -lt 400) { return $true }
        if ($script:OwnServer -and $script:ServerProcess -and $script:ServerProcess.HasExited) {
            throw ("后端进程提前退出（exit code {0}）。stderr 尾部：{1}" -f $script:ServerProcess.ExitCode, (Get-LogTail $script:ServerErrLog 20))
        }
        if ($script:StaticProcess -and $script:StaticProcess.HasExited) {
            throw ("静态服务器提前退出（exit code {0}）。日志尾部：{1}" -f $script:StaticProcess.ExitCode, (Get-LogTail $script:StaticServerErrLog 20))
        }
        Start-Sleep -Milliseconds 250
    }
    return $false
}

function Prepare-QtEnvironment {
    if (-not (Test-Path (Join-Path $QtDir 'lib\cmake\Qt6\Qt6Config.cmake'))) {
        Write-Host ("[shot] 警告：未找到 Qt（{0}），若可执行文件依赖 Qt DLL 可能启动失败" -f $QtDir) -ForegroundColor Yellow
        return
    }
    $env:PATH = (Join-Path $QtDir 'bin') + ';' + $env:PATH
    $plugins = Join-Path $QtDir 'plugins'
    if (Test-Path $plugins) { $env:QT_PLUGIN_PATH = $plugins }
}

function Start-Backend {
    Add-Type -AssemblyName System.Drawing
    Prepare-QtEnvironment
    $dbDir = Split-Path -Parent $DbPath
    if (-not (Test-Path $dbDir)) { New-Item -ItemType Directory -Force -Path $dbDir | Out-Null }
    foreach ($file in @($DbPath, "$DbPath-wal", "$DbPath-shm")) {
        if (Test-Path $file) { Remove-Item -Path $file -Force }
    }
    $argList = @('--host', '127.0.0.1', '--port', "$($script:Port)", '--db', $DbPath, '--web-root', $WebRoot)
    Write-Host ('[shot] 启动后端：' + $ExePath + ' ' + ($argList -join ' '))
    $script:ServerProcess = Start-Process -FilePath $ExePath -ArgumentList $argList -WorkingDirectory $script:Root -PassThru -NoNewWindow -RedirectStandardOutput $script:ServerLog -RedirectStandardError $script:ServerErrLog
    $script:OwnServer = $true
    $script:ServerMode = 'backend'
}

function Start-StaticServer {
    $nodeCommand = Get-Command node -ErrorAction SilentlyContinue
    if (-not $nodeCommand) { throw '未找到 node，无法启动临时静态服务器。' }
    if (-not (Test-Path $script:QaDir)) { New-Item -ItemType Directory -Force -Path $script:QaDir | Out-Null }
    $staticScript = Join-Path $script:QaDir 'static-server.cjs'
    $staticCode = @'
const http = require("http");
const fs = require("fs");
const path = require("path");
const root = path.resolve(process.argv[2]);
const port = Number(process.argv[3]);
const mime = {
  ".html": "text/html; charset=utf-8", ".css": "text/css; charset=utf-8",
  ".js": "application/javascript; charset=utf-8", ".mjs": "application/javascript; charset=utf-8",
  ".json": "application/json; charset=utf-8", ".png": "image/png", ".jpg": "image/jpeg",
  ".jpeg": "image/jpeg", ".gif": "image/gif", ".svg": "image/svg+xml", ".ico": "image/x-icon",
  ".csv": "text/csv; charset=utf-8", ".woff2": "font/woff2", ".woff": "font/woff", ".ttf": "font/ttf"
};
http.createServer(function (req, res) {
  let pathname = "/";
  try { pathname = decodeURIComponent((req.url || "/").split("?")[0]); } catch (e) { pathname = "/"; }
  if (pathname === "/") pathname = "/login.html";
  const file = path.resolve(root, "." + pathname);
  if (!file.startsWith(root + path.sep)) { res.writeHead(403); res.end("403 Forbidden"); return; }
  fs.stat(file, function (err, stat) {
    if (err || !stat.isFile()) { res.writeHead(404); res.end("404 Not Found"); return; }
    res.writeHead(200, { "Content-Type": mime[path.extname(file).toLowerCase()] || "application/octet-stream", "Cache-Control": "no-store" });
    fs.createReadStream(file).pipe(res);
  });
}).listen(port, "127.0.0.1", function () { console.log("STATIC_READY"); });
'@
    Set-Content -Path $staticScript -Value $staticCode -Encoding UTF8
    Write-Host ('[shot] 启动临时静态服务器：{0} 端口 {1}' -f $WebRoot, $script:Port)
    $script:StaticProcess = Start-Process -FilePath $nodeCommand.Source -ArgumentList @($staticScript, $WebRoot, "$($script:Port)") -PassThru -NoNewWindow -RedirectStandardOutput $script:StaticServerLog -RedirectStandardError $script:StaticServerErrLog
    $script:ServerMode = 'static'
}

function Stop-PreparedServers {
    if ($script:OwnServer -and $script:ServerProcess) {
        try {
            if (-not $script:ServerProcess.HasExited) {
                Stop-Process -Id $script:ServerProcess.Id -Force -ErrorAction SilentlyContinue
                $null = $script:ServerProcess.WaitForExit(10000)
            }
        } catch { }
        Write-Host ('[shot] 已停止后端进程（PID {0}）' -f $script:ServerProcess.Id)
        $script:ServerProcess = $null
    }
    if ($script:StaticProcess) {
        try {
            if (-not $script:StaticProcess.HasExited) { Stop-Process -Id $script:StaticProcess.Id -Force -ErrorAction SilentlyContinue }
        } catch { }
        Write-Host '[shot] 已停止临时静态服务器'
        $script:StaticProcess = $null
    }
}

# ----------------------------------------------------------------------------
# 3. Edge headless 截图（登录页）
# ----------------------------------------------------------------------------
function Invoke-EdgeShot {
    param([string]$Url, [string]$OutFile, [int]$Width, [int]$Height)
    $profile = Join-Path $script:QaDir ('edge-shot-profile-' + $Width + 'x' + $Height)
    if (Test-Path $profile) { Remove-Item -Path $profile -Recurse -Force -ErrorAction SilentlyContinue }
    if (Test-Path $OutFile) { Remove-Item -Path $OutFile -Force }
    $shotOut = Join-Path $script:QaDir 'edge-shot-out.log'
    $shotErr = Join-Path $script:QaDir 'edge-shot-err.log'
    $edgeArgs = @(
        '--headless=new', '--disable-gpu', '--hide-scrollbars', '--no-first-run', '--no-default-browser-check',
        '--force-device-scale-factor=1', '--virtual-time-budget=5000',
        ("--user-data-dir=" + $profile), ("--screenshot=" + $OutFile), ("--window-size=" + $Width + ',' + $Height), $Url
    )
    $proc = Start-Process -FilePath $script:Edge -ArgumentList $edgeArgs -PassThru -NoNewWindow -RedirectStandardOutput $shotOut -RedirectStandardError $shotErr
    $finished = $proc.WaitForExit(90000)
    if (-not $finished) {
        Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
        throw ("Edge 截图超时：{0}" -f $Url)
    }
    Start-Sleep -Milliseconds 400
    if (-not (Test-Path $OutFile)) {
        throw ("Edge 未生成截图：{0}（stderr 尾部：{1}）" -f $OutFile, (Get-LogTail $shotErr 10))
    }
    $size = (Get-Item $OutFile).Length
    if ($size -lt 5000) { throw ("截图文件过小（{0} 字节）：{1}" -f $size, $OutFile) }
    return $size
}

# ----------------------------------------------------------------------------
# 4. CDP 截图（已登录主页）与 UI 检查
# ----------------------------------------------------------------------------
function Invoke-CdpShots {
    param([string]$Base, [string]$OutDir, [switch]$LoginOnly)
    $nodeCommand = Get-Command node -ErrorAction SilentlyContinue
    if (-not $nodeCommand) { throw '未找到 node，无法执行 CDP 截图。' }
    $cdpScript = Join-Path $script:TestsDir 'cdp-shot.mjs'
    if (-not (Test-Path $cdpScript)) { throw ("缺少 CDP 辅助脚本：{0}" -f $cdpScript) }

    $profile = Join-Path $script:QaDir 'edge-cdp-profile'
    if (Test-Path $profile) { Remove-Item -Path $profile -Recurse -Force -ErrorAction SilentlyContinue }
    $edgeOut = Join-Path $script:QaDir 'edge-cdp-out.log'
    $edgeErr = Join-Path $script:QaDir 'edge-cdp-err.log'
    $edgeArgs = @(
        '--headless=new', '--disable-gpu', '--hide-scrollbars', '--no-first-run', '--no-default-browser-check',
        '--disable-extensions', '--remote-allow-origins=*',
        ("--remote-debugging-port=" + $EdgeDebugPort), ("--user-data-dir=" + $profile), 'about:blank'
    )
    Write-Host ('[shot] 启动 Edge（CDP 端口 {0}）…' -f $EdgeDebugPort)
    $edgeProc = Start-Process -FilePath $script:Edge -ArgumentList $edgeArgs -PassThru -NoNewWindow -RedirectStandardOutput $edgeOut -RedirectStandardError $edgeErr
    try {
        $deadline = (Get-Date).AddSeconds(30)
        $ready = $false
        while ((Get-Date) -lt $deadline) {
            if ($edgeProc.HasExited) { throw ("Edge 提前退出（exit code {0}）。stderr 尾部：{1}" -f $edgeProc.ExitCode, (Get-LogTail $edgeErr 15)) }
            $probe = Invoke-AbsoluteGet -Url ('http://127.0.0.1:' + $EdgeDebugPort + '/json/version')
            if ($probe.Status -eq 200) { $ready = $true; break }
            Start-Sleep -Milliseconds 250
        }
        if (-not $ready) { throw 'Edge 调试端口在 30 秒内未就绪。' }

        $reportPath = Join-Path $script:QaDir 'cdp-report.json'
        if (Test-Path $reportPath) { Remove-Item -Path $reportPath -Force }
        $nodeOut = Join-Path $script:QaDir 'cdp-node-out.log'
        $nodeErr = Join-Path $script:QaDir 'cdp-node-err.log'
        $nodeArgs = @(
            $cdpScript,
            '--cdp-port', "$EdgeDebugPort",
            '--login-url', ($Base.TrimEnd('/') + '/login.html'),
            '--index-url', ($Base.TrimEnd('/') + '/index.html'),
            '--username', 'teacher',
            '--password', 'Class@2026',
            '--out-dir', $OutDir,
            '--report', $reportPath,
            '--desktop', '1440x900',
            '--mobile', '390x844',
            '--extra-sizes', '375x812,360x800,320x568'
        )
        if ($LoginOnly) { $nodeArgs += @('--login-only') }
        $nodeProc = Start-Process -FilePath $nodeCommand.Source -ArgumentList $nodeArgs -PassThru -NoNewWindow -RedirectStandardOutput $nodeOut -RedirectStandardError $nodeErr
        $finished = $nodeProc.WaitForExit(150000)
        if (-not $finished) {
            Stop-Process -Id $nodeProc.Id -Force -ErrorAction SilentlyContinue
            throw 'CDP 截图超时（>150 秒）'
        }
        $nodeExit = $nodeProc.ExitCode
        if ($null -eq $nodeExit) {
            try { $nodeProc.Refresh(); $nodeExit = $nodeProc.ExitCode } catch { }
        }
        if ($null -ne $nodeExit -and $nodeExit -ne 0) {
            throw ("CDP 截图失败（exit {0}）。stderr 尾部：{1}" -f $nodeExit, (Get-LogTail $nodeErr 20))
        }
        if (-not (Test-Path $reportPath)) { throw 'CDP 截图未生成检查报告 JSON。' }
        $reportText = [System.IO.File]::ReadAllText($reportPath, [System.Text.Encoding]::UTF8)
        return ($reportText | ConvertFrom-Json)
    } finally {
        if (-not $edgeProc.HasExited) { Stop-Process -Id $edgeProc.Id -Force -ErrorAction SilentlyContinue }
        if (-not $KeepProfile) {
            Start-Sleep -Milliseconds 600
            Remove-Item -Path $profile -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

function Test-ViewportCheck {
    param([object]$Info, [string]$Label)
    if ($null -eq $Info) {
        Check ($Label + " 布局检查") $false "CDP 未返回该宽度数据"
        return
    }
    $overflow = [double]$Info.overflowX
    Check ($Label + " 无横向溢出") ($overflow -le 1) ("overflowX={0}px scrollWidth={1} innerWidth={2}" -f $Info.overflowX, $Info.scrollWidth, $Info.innerWidth)
    $clippedCount = 0
    if ($null -ne $Info.clipped) { $clippedCount = @($Info.clipped).Count }
    $clippedPreview = ""
    if ($clippedCount -gt 0) {
        $clippedPreview = (($Info.clipped | Select-Object -First 3 | ForEach-Object { "[" + $_.sel + "] right=" + $_.right }) -join " | ")
    }
    Check ($Label + " 关键元素未被裁切") ($clippedCount -eq 0) ("超出视口元素 {0} 个：{1}" -f $clippedCount, $clippedPreview)
}

function Add-CdpChecks {
    param([object]$Report, [string]$Mode, [switch]$LoginOnly)
    $isBackend = ($Mode -eq 'backend' -or $Mode -eq 'external')
    $checks = $Report.checks

    Test-ViewportCheck -Info $checks.loginDesktop -Label '登录页桌面（1440x900）'
    Test-ViewportCheck -Info $checks.loginMobile -Label '登录页手机（390x844）'

    if (-not $LoginOnly) {
        if ($checks.indexDesktop) {
            Check '主页桌面渲染完成（排行榜有数据 / 顶栏已加载）' ([bool]$checks.indexDesktop.renderOk) ("renderOk={0} rankRows={1}" -f $checks.indexDesktop.renderOk, $checks.indexDesktop.rankRows)
            Test-ViewportCheck -Info $checks.indexDesktop -Label '主页桌面（1440x900）'
            if ($isBackend) {
                Check '主页顶栏显示当前用户姓名（王老师）' ([string]$checks.indexDesktop.userName -match '王老师') ("userName=[{0}]" -f $checks.indexDesktop.userName)
                Check '主页顶栏显示角色标签（教师）' ([string]$checks.indexDesktop.roleTag -match '教师') ("roleTag=[{0}]" -f $checks.indexDesktop.roleTag)
                Check '主页未显示接口错误 / 离线降级横幅' (-not [bool]$checks.indexDesktop.appAlertShown) ("appAlertShown={0} text=[{1}]" -f $checks.indexDesktop.appAlertShown, $checks.indexDesktop.appAlertText)
                Check '主页数据状态显示为已同步' ([string]$checks.indexDesktop.netStatus -match '同步') ("netStatus=[{0}]" -f $checks.indexDesktop.netStatus)
            }
        } else {
            Check '主页桌面 UI 检查' $false 'CDP 未返回 indexDesktop 数据'
        }
        if ($checks.indexMobile) {
            Test-ViewportCheck -Info $checks.indexMobile -Label '主页手机（390x844）'
        } else {
            Check '主页手机 UI 检查' $false 'CDP 未返回 indexMobile 数据'
        }
    }

    $allErrors = @($Report.errors)
    $jsErrors = @($allErrors | Where-Object { $_.kind -eq 'js-exception' -or $_.kind -eq 'console-error' })
    $jsPreview = ''
    if ($jsErrors.Count -gt 0) {
        $jsPreview = (($jsErrors | Select-Object -First 3 | ForEach-Object { '[' + $_.stage + '] ' + $_.text }) -join ' | ')
    }
    Check '页面无 JavaScript 报错 / console.error' ($jsErrors.Count -eq 0) ("共 {0} 条：{1}" -f $jsErrors.Count, $jsPreview)

    $netErrors = @($allErrors | Where-Object { $_.kind -eq 'log-error' })
    $netPreview = ''
    if ($netErrors.Count -gt 0) {
        $netPreview = (($netErrors | Select-Object -First 3 | ForEach-Object { '[' + $_.stage + '] ' + $_.text }) -join ' | ')
    }
    if ($isBackend) {
        Check '页面无网络资源加载错误' ($netErrors.Count -eq 0) ("共 {0} 条：{1}" -f $netErrors.Count, $netPreview)
    } else {
        Check '页面无网络资源加载错误（静态模式可能因无 API 出现 404，仅告警）' ($netErrors.Count -eq 0) ("共 {0} 条：{1}" -f $netErrors.Count, $netPreview) -WarnOnly
    }

    # 额外手机宽度（375 / 360 / 320）：确认无横向溢出与元素裁切
    if ($null -ne $checks.loginExtra) {
        foreach ($prop in @($checks.loginExtra.PSObject.Properties)) {
            Test-ViewportCheck -Info $prop.Value -Label ('登录页 ' + $prop.Name)
        }
    }
    if ((-not $LoginOnly) -and ($null -ne $checks.indexExtra)) {
        foreach ($prop in @($checks.indexExtra.PSObject.Properties)) {
            Test-ViewportCheck -Info $prop.Value -Label ('主页 ' + $prop.Name)
        }
    }
}

# ----------------------------------------------------------------------------
# 5. 主流程
# ----------------------------------------------------------------------------
Write-Host ''
Write-Host ('=' * 72) -ForegroundColor Cyan
Write-Host ' 课堂签到小助手 · 联网版 —— 截图验收（Edge headless + CDP）' -ForegroundColor Cyan
Write-Host ('=' * 72) -ForegroundColor Cyan
Write-Host (" PowerShell ：{0}" -f $PSVersionTable.PSVersion.ToString())
Write-Host (" 项目根目录：{0}" -f $script:Root)
Write-Host (" 截图输出　：{0}" -f $OutDir)
Write-Host ''

if (-not (Test-Path $script:QaDir)) { New-Item -ItemType Directory -Force -Path $script:QaDir | Out-Null }
if (-not (Test-Path $OutDir)) { New-Item -ItemType Directory -Force -Path $OutDir | Out-Null }

try {
    $script:Edge = Find-Edge
    Write-Host ("[shot] Edge：{0}" -f $script:Edge)

    if ($BaseUrl) {
        $script:Base = $BaseUrl.TrimEnd('/')
        $uri = [System.Uri]::new($script:Base)
        $script:Port = $uri.Port
        $script:ServerMode = 'external'
        Write-Host ("[shot] 外部服务模式：{0}（不启动 / 不终止进程）" -f $script:Base) -ForegroundColor Yellow
    } elseif ($StaticOnly) {
        $script:Port = Find-FreePort -Preferred $Port
        Start-StaticServer
        $script:Base = 'http://127.0.0.1:' + $script:Port
    } elseif (Test-Path $ExePath) {
        $script:Port = Find-FreePort -Preferred $Port
        Start-Backend
        $script:Base = 'http://127.0.0.1:' + $script:Port
    } else {
        Write-Host ("[shot] 未找到可执行文件 {0}，降级为临时静态服务器（仅登录页可验收，主页已登录截图跳过）" -f $ExePath) -ForegroundColor Yellow
        $script:Port = Find-FreePort -Preferred $Port
        Start-StaticServer
        $script:Base = 'http://127.0.0.1:' + $script:Port
    }

    if ($script:ServerMode -eq 'static') {
        $ready = Wait-HttpReady -Url ($script:Base + '/login.html') -TimeoutSec $StartupTimeoutSec
        $readyUrl = $script:Base + '/login.html'
    } else {
        $ready = Wait-HttpReady -Url ($script:Base + '/api/health') -TimeoutSec $StartupTimeoutSec
        $readyUrl = $script:Base + '/api/health'
    }
    if (-not $ready) { throw ("服务在 {0} 秒内未就绪：{1}" -f $StartupTimeoutSec, $readyUrl) }
    Write-Host ("[shot] 服务已就绪：{0}（模式：{1}）" -f $script:Base, $script:ServerMode) -ForegroundColor Green

    # ---------- 截图与 UI 验收（Edge headless + CDP）----------
    Write-Section '截图与 UI 验收（Edge headless + CDP）'
    $detailLines = New-Object System.Collections.ArrayList
    $indexShotWanted = (-not $SkipIndexShot) -and ($script:ServerMode -ne 'static')
    $nodeCommand = Get-Command node -ErrorAction SilentlyContinue
    $cdpScriptPath = Join-Path $script:TestsDir 'cdp-shot.mjs'
    $cdpAvailable = ($null -ne $nodeCommand) -and (Test-Path $cdpScriptPath)
    $cdpReport = $null

    if ($cdpAvailable) {
        try {
            if ($indexShotWanted) {
                $cdpReport = Invoke-CdpShots -Base $script:Base -OutDir $OutDir
                Add-CdpChecks -Report $cdpReport -Mode $script:ServerMode
            } else {
                if ($SkipIndexShot) {
                    Add-Result -Name '已登录主页截图' -Status 'WARN' -Detail '已指定 -SkipIndexShot，跳过主页截图（仅截登录页）'
                } elseif ($script:ServerMode -eq 'static') {
                    Add-Result -Name '已登录主页截图' -Status 'WARN' -Detail '静态服务器模式无后端 API，跳过已登录主页验收（需先构建 attendance_server）'
                }
                $cdpReport = Invoke-CdpShots -Base $script:Base -OutDir $OutDir -LoginOnly
                Add-CdpChecks -Report $cdpReport -Mode $script:ServerMode -LoginOnly
            }
        } catch {
            Check 'Edge + CDP 截图与 UI 检查' $false $_.Exception.Message
            $cdpReport = $null
        }
    } else {
        Add-Result -Name 'Edge + CDP 截图' -Status 'WARN' -Detail '未找到 Node 或 tests/cdp-shot.mjs，使用 Edge --screenshot 兜底（CSS 过渡动画可能未完成，结果仅供参考）'
    }

    # CDP 不可用时兜底：用 Edge --screenshot 截登录页（headless 直接截图可能捕获到过渡中间态，仅兜底）
    if ($null -eq $cdpReport) {
        try {
            $fallbackSize = Invoke-EdgeShot -Url ($script:Base + '/login.html') -OutFile (Join-Path $OutDir 'login-desktop.png') -Width 1440 -Height 900
            Check '登录页桌面截图已生成（Edge 兜底模式）' ($fallbackSize -gt 5000) ("{0} 字节" -f $fallbackSize)
        } catch {
            Check '登录页桌面截图' $false $_.Exception.Message
        }
        try {
            $fallbackSize = Invoke-EdgeShot -Url ($script:Base + '/login.html') -OutFile (Join-Path $OutDir 'login-mobile.png') -Width 390 -Height 844
            Check '登录页手机截图已生成（Edge 兜底模式）' ($fallbackSize -gt 5000) ("{0} 字节" -f $fallbackSize)
        } catch {
            Check '登录页手机截图' $false $_.Exception.Message
        }
    }

    # ---------- 截图文件与尺寸校验 ----------
    Write-Section '截图文件与尺寸校验'
    $expectedShots = @(
        [pscustomobject]@{ Name = 'login-desktop.png'; Width = 1440; Height = 900; Label = '登录页桌面' },
        [pscustomobject]@{ Name = 'login-mobile.png'; Width = 390; Height = 844; Label = '登录页手机' }
    )
    if ($indexShotWanted) {
        $expectedShots += @(
            [pscustomobject]@{ Name = 'index-desktop.png'; Width = 1440; Height = 900; Label = '已登录主页桌面' },
            [pscustomobject]@{ Name = 'index-mobile.png'; Width = 390; Height = 844; Label = '已登录主页手机' }
        )
    }
    foreach ($shot in $expectedShots) {
        $shotPath = Join-Path $OutDir $shot.Name
        if (-not (Test-Path $shotPath)) {
            Check ($shot.Label + '截图已生成（' + $shot.Name + '）') $false '文件不存在'
            continue
        }
        try {
            $shotBytes = (Get-Item $shotPath).Length
            $shotInfo = Get-ImageSize -Path $shotPath
            Check ($shot.Label + '截图已生成且尺寸正确（' + $shot.Name + ' ' + $shot.Width + 'x' + $shot.Height + '）') (($shotBytes -gt 5000) -and ($shotInfo.Width -eq $shot.Width) -and ($shotInfo.Height -eq $shot.Height)) ("实际 {0}x{1}，{2} 字节" -f $shotInfo.Width, $shotInfo.Height, $shotBytes)
            [void]$detailLines.Add(('{0}  {1}x{2}  {3:N0} KB' -f $shot.Name, $shotInfo.Width, $shotInfo.Height, ($shotBytes / 1KB)))
        } catch {
            Check ($shot.Label + '截图校验') $false $_.Exception.Message
        }
    }
} catch {
    Add-Result -Name '环境准备 / 服务启动' -Status 'FAIL' -Detail (($_.Exception.Message -replace '\s+', ' ').Trim())
} finally {
    Stop-PreparedServers
    if ($null -ne $script:HttpClient) { $script:HttpClient.Dispose() }
}

# ----------------------------------------------------------------------------
# 6. 汇总
# ----------------------------------------------------------------------------
$total = $script:Pass + $script:Fail + $script:Warn
$elapsed = (Get-Date) - $script:StartedAt
Write-Host ''
Write-Host ('=' * 72) -ForegroundColor Cyan
if ($script:Fail -eq 0) {
    Write-Host (" 截图验收汇总：PASS {0} / WARN {1} / FAIL {2} / 共 {3} —— 通过（无 FAIL）" -f $script:Pass, $script:Warn, $script:Fail, $total) -ForegroundColor Green
} else {
    Write-Host (" 截图验收汇总：PASS {0} / WARN {1} / FAIL {2} / 共 {3} —— 存在失败项" -f $script:Pass, $script:Warn, $script:Fail, $total) -ForegroundColor Red
}
Write-Host (" 服务地址：{0}  模式：{1}" -f $script:Base, $script:ServerMode)
Write-Host (" 截图目录：{0}" -f $OutDir)
Write-Host (" 总耗时：{0:N1} 秒" -f $elapsed.TotalSeconds)
if ($detailLines -and $detailLines.Count -gt 0) {
    Write-Host ''
    Write-Host ' 截图清单：' -ForegroundColor Cyan
    foreach ($line in $detailLines) { Write-Host ('   ' + $line) -ForegroundColor Gray }
}
if ($script:Fail -gt 0) {
    Write-Host ''
    Write-Host ' 失败项清单：' -ForegroundColor Red
    $index = 1
    foreach ($item in $script:Results) {
        if ($item.Status -eq 'FAIL') {
            Write-Host ("  {0}. {1} -> {2}" -f $index, $item.Name, $item.Detail) -ForegroundColor Red
            $index++
        }
    }
}
Write-Host ('=' * 72) -ForegroundColor Cyan

$resultPath = Join-Path $script:QaDir 'screenshot-results.txt'
try {
    $lines = New-Object System.Collections.ArrayList
    [void]$lines.Add('课堂签到小助手 · 联网版 —— 截图验收结果')
    [void]$lines.Add('时间：' + (Get-Date).ToString('yyyy-MM-dd HH:mm:ss zzz'))
    [void]$lines.Add('服务：' + $script:Base + '（模式：' + $script:ServerMode + '）')
    [void]$lines.Add('截图目录：' + $OutDir)
    [void]$lines.Add('')
    foreach ($item in $script:Results) {
        $detail = ''
        if ($item.Detail) { $detail = ' -> ' + $item.Detail }
        [void]$lines.Add(('[{0}] {1}{2}' -f $item.Status, $item.Name, $detail))
    }
    [void]$lines.Add('')
    [void]$lines.Add(('PASS {0} / WARN {1} / FAIL {2} / 共 {3}，耗时 {4:N1} 秒' -f $script:Pass, $script:Warn, $script:Fail, $total, $elapsed.TotalSeconds))
    $lines | Set-Content -Path $resultPath -Encoding UTF8
    Write-Host (" 详细结果已写入：{0}" -f $resultPath) -ForegroundColor DarkGray
} catch {
    Write-Host (" 写入结果文件失败：{0}" -f $_.Exception.Message) -ForegroundColor Yellow
}

if ($script:Fail -gt 0) { exit 1 }
exit 0
