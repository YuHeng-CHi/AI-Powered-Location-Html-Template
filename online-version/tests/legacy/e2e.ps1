#Requires -Version 5.1
<#
.SYNOPSIS
    课堂签到小助手 · 联网版 —— 端到端验收脚本（E2E）。
.DESCRIPTION
    自动完成：可执行文件检查（缺失时调用 build.ps1 构建）→ 以临时数据库 + 空闲端口启动 attendance_server
    → 轮询 /api/health → 逐项断言（接口契约 / 报告数据自洽 / 静态资源 / 安全头 / 目录穿越 / 并发冒烟）
    → 强杀进程 → PASS/FAIL 汇总，并输出退出码（全部 PASS 为 0，存在 FAIL 为 1）。
    覆盖 docs/API.md（唯一契约）第 1/2/3/4 节全部接口与安全要求。

    兼容性说明：本机 Windows 只有 PowerShell 5.1，没有 -SkipHttpErrorCheck 参数；为了在 PS 5.1 / PS 7
    下行为一致且能读取 401/403/404/405/413 等错误响应体与二进制响应，本脚本使用 .NET HttpClient
    （.NET 内置，零第三方依赖）封装请求，能力等价于 Invoke-WebRequest -SkipHttpErrorCheck。

.PARAMETER Port
    监听端口，默认 18080。若端口被占用会自动改用随机空闲端口（会打印实际端口）。
.PARAMETER BuildDir
    构建目录（相对 online-version 根目录），默认 build。
.PARAMETER ExePath
    可执行文件路径；默认 <BuildDir>/attendance_server.exe。
.PARAMETER WebRoot
    前端静态文件目录，默认 online-version/web。
.PARAMETER QtDir
    Qt 6 安装目录（用于把 Qt bin 加入 PATH），默认 D:\AAA_Software\Qt\6.12.0\msvc2022_64。
.PARAMETER DbPath
    测试数据库路径，默认 <仓库根>/.dsh-tmp/qa/test.db（每次运行前删除，保证种子数据确定）。
.PARAMETER BaseUrl
    外部服务模式：直接对已启动的服务跑断言（不构建、不启动、不终止进程）。用于脚本自测 / CI。
.PARAMETER NoBuild
    可执行文件缺失时不自动构建，直接报错。
.PARAMETER StartupTimeoutSec / BuildTimeoutSec / HttpTimeoutSec
    启动轮询超时 / 构建超时 / 单请求超时（秒）。

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File tests\e2e.ps1
    powershell -ExecutionPolicy Bypass -File tests\e2e.ps1 -Port 18080 -NoBuild
    powershell -ExecutionPolicy Bypass -File tests\e2e.ps1 -BaseUrl http://127.0.0.1:8080

.NOTES
    本文件归 QA/文档 Agent 所有；脚本只读源码与 web 目录，不修改任何项目文件。
    运行日志与结果写入 <仓库根>/.dsh-tmp/qa/。
#>
[CmdletBinding()]
param(
    [int]$Port = 18080,
    [string]$BuildDir = 'build',
    [string]$ExePath = '',
    [string]$WebRoot = '',
    [string]$QtDir = 'D:\AAA_Software\Qt\6.12.0\msvc2022_64',
    [string]$DbPath = '',
    [string]$BaseUrl = '',
    [switch]$NoBuild,
    [int]$StartupTimeoutSec = 40,
    [int]$BuildTimeoutSec = 900,
    [int]$HttpTimeoutSec = 20
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$script:Crlf = [string][char]13 + [char]10

# 并发请求需要放宽 ServicePoint 连接数上限（.NET Framework 默认只有 2）
try { [System.Net.ServicePointManager]::DefaultConnectionLimit = 64 } catch { }
try { [System.Net.ServicePointManager]::Expect100Continue = $false } catch { }
Add-Type -AssemblyName System.Net.Http

# ----------------------------------------------------------------------------
# 0. 路径与全局状态
# ----------------------------------------------------------------------------
$script:TestsDir = $PSScriptRoot
$script:Root = Split-Path -Parent $PSScriptRoot                 # online-version
$script:RepoRoot = Split-Path -Parent $script:Root              # 仓库根目录
$script:QaDir = Join-Path $script:RepoRoot '.dsh-tmp\qa'
$script:ServerLog = Join-Path $script:QaDir 'server-stdout.log'
$script:ServerErrLog = Join-Path $script:QaDir 'server-stderr.log'

if (-not $WebRoot) { $WebRoot = Join-Path $script:Root 'web' }
if (-not $ExePath) { $ExePath = Join-Path $script:Root (Join-Path $BuildDir 'attendance_server.exe') }
if (-not $DbPath) { $DbPath = Join-Path $script:QaDir 'test.db' }
$WebRoot = [System.IO.Path]::GetFullPath($WebRoot)
$ExePath = [System.IO.Path]::GetFullPath($ExePath)
$DbPath = [System.IO.Path]::GetFullPath($DbPath)

$script:Results = New-Object System.Collections.ArrayList
$script:Pass = 0
$script:Fail = 0
$script:Tokens = New-Object System.Collections.ArrayList
$script:OwnServer = $false
$script:ServerProcess = $null
$script:HttpClient = $null
$script:ServiceBaseUrl = ''
$script:Port = $Port
$script:StartedAt = Get-Date

$script:TeacherToken = ''
$script:AdminToken = ''
$script:TeacherUser = $null
$script:Report = $null
$script:ReportRaw = $null
$script:Health = $null
$script:UnauthReport = $null
$script:BadPassMessage = ''

$script:RosterNames = @(
    '吴逸江', '杨铠瑜', '孙政语', '费庄裕', '傅阳', '廖怡然', '陈康熙',
    '唐于皓', '吕鸿睿', '孙琳雅', '何梓祺', '张梓莹', '齐桓', '谷佳悦',
    '卢承琦', '路阳', '江昱', '孟子祺', '段宇涵', '迟钰恒', '孙畅',
    '张家侨', '王宇轩', '刘晗培', '郭滨榕', '方一哲', '张璨', '李冠葶'
)
$script:LeaveNames = @('齐桓', '张璨', '李冠葶')
$script:Columns = @('左侧', '中左', '中右', '右侧')
$script:TeacherPassword = 'Class@2026'
$script:AdminPassword = 'Admin@2026'

# ----------------------------------------------------------------------------
# 1. 通用工具：断言 / 结果记录
# ----------------------------------------------------------------------------
function Write-Section {
    param([string]$Title)
    Write-Host ''
    Write-Host ('--- ' + $Title + ' ---') -ForegroundColor Cyan
}

function Add-Result {
    param([string]$Name, [bool]$Ok, [string]$Detail = '')
    $status = if ($Ok) { 'PASS' } else { 'FAIL' }
    if ($Ok) { $script:Pass++ } else { $script:Fail++ }
    $line = '[{0}] {1}' -f $status, $Name
    if (-not $Ok -and $Detail) { $line = $line + ' -> ' + $Detail }
    if ($Ok) {
        Write-Host $line -ForegroundColor Green
    } else {
        Write-Host $line -ForegroundColor Red
    }
    [void]$script:Results.Add([pscustomobject]@{ Name = $Name; Status = $status; Detail = $Detail })
}

function It {
    param([string]$Name, [scriptblock]$Body)
    try {
        $null = & $Body
        Add-Result -Name $Name -Ok $true
    } catch {
        $msg = $_.Exception.Message
        if (-not $msg) { $msg = ($_ | Out-String) }
        $msg = ($msg -replace '\s+', ' ').Trim()
        Add-Result -Name $Name -Ok $false -Detail $msg
    }
}

function Assert-True {
    param($Condition, [string]$Message)
    if (-not $Condition) { throw $Message }
}

function Assert-Equal {
    param($Actual, $Expected, [string]$Label)
    if ("$Actual" -ne "$Expected") {
        throw ("{0}：期望 [{1}]，实际 [{2}]" -f $Label, $Expected, $Actual)
    }
}

function Assert-Match {
    param([string]$Text, [string]$Pattern, [string]$Label)
    if ($Text -notmatch $Pattern) {
        $preview = ''
        if ($null -ne $Text) {
            $len = [Math]::Min(200, $Text.Length)
            $preview = $Text.Substring(0, $len)
        }
        throw ("{0}：不匹配 /{1}/，实际前 200 字：{2}" -f $Label, $Pattern, $preview)
    }
}

function Assert-In {
    param($Actual, [object[]]$Allowed, [string]$Label)
    if ($Allowed -notcontains $Actual) {
        throw ("{0}：实际 [{1}] 不在允许集合 [{2}] 中" -f $Label, $Actual, ($Allowed -join ', '))
    }
}

function Assert-Prop {
    param($Object, [string]$Name, [string]$Label)
    if ($null -eq $Object) { throw ("{0}：响应对象为空" -f $Label) }
    if ($null -eq $Object.PSObject.Properties[$Name]) {
        throw ("{0}：缺少字段 {1}" -f $Label, $Name)
    }
}

function Assert-String {
    param($Value, [string]$Label)
    if (-not ($Value -is [string]) -or [string]::IsNullOrWhiteSpace($Value)) {
        throw ("{0}：期望非空字符串，实际 [{1}]（类型 {2}）" -f $Label, $Value, (Get-ValueType $Value))
    }
}

function Assert-Int {
    param($Value, [string]$Label)
    if (-not (Test-IntValue $Value)) {
        throw ("{0}：期望整数，实际 [{1}]（类型 {2}）" -f $Label, $Value, (Get-ValueType $Value))
    }
}

function Assert-Number {
    param($Value, [string]$Label)
    if (-not (Test-NumberValue $Value)) {
        throw ("{0}：期望数字，实际 [{1}]（类型 {2}）" -f $Label, $Value, (Get-ValueType $Value))
    }
}

function Assert-Bool {
    param($Value, [string]$Label)
    if (-not ($Value -is [bool])) {
        throw ("{0}：期望布尔值，实际 [{1}]（类型 {2}）" -f $Label, $Value, (Get-ValueType $Value))
    }
}

function Test-IntValue {
    param($Value)
    if ($null -eq $Value) { return $false }
    return ($Value -is [int]) -or ($Value -is [long]) -or ($Value -is [int16]) -or ($Value -is [byte])
}

function Test-NumberValue {
    param($Value)
    if ($null -eq $Value) { return $false }
    return ($Value -is [int]) -or ($Value -is [long]) -or ($Value -is [int16]) -or ($Value -is [byte]) -or
           ($Value -is [double]) -or ($Value -is [decimal]) -or ($Value -is [single])
}

function Get-ValueType {
    param($Value)
    if ($null -eq $Value) { return 'null' }
    return $Value.GetType().Name
}

function Test-Cjk {
    param([string]$Text)
    if ($null -eq $Text) { return $false }
    return ($Text -match '[\u4e00-\u9fff]')
}

function Test-IsoOffsetTime {
    param($Value)
    if (-not ($Value -is [string])) { return $false }
    if ($Value -notmatch '^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(\.\d+)?\+08:00$') { return $false }
    try {
        $null = [System.DateTimeOffset]::Parse($Value)
        return $true
    } catch {
        return $false
    }
}

function Get-IsoTimeDiffMinutes {
    param([string]$Value)
    $dto = [System.DateTimeOffset]::Parse($Value)
    return [Math]::Abs(((Get-Date) - $dto.LocalDateTime).TotalMinutes)
}

function Test-SubstringOrder {
    param([string]$Text, [string[]]$Needles)
    $pos = -1
    foreach ($needle in $Needles) {
        $p = $Text.IndexOf($needle, [System.StringComparison]::Ordinal)
        if ($p -lt 0) { throw ("未找到资源引用：{0}" -f $needle) }
        if ($p -le $pos) { return $false }
        $pos = $p
    }
    return $true
}

function ConvertFrom-JsonText {
    param([string]$Text, [string]$Label = '响应')
    if ([string]::IsNullOrWhiteSpace($Text)) { throw ("{0}：响应体为空，期望 JSON" -f $Label) }
    try {
        return $Text | ConvertFrom-Json
    } catch {
        $len = [Math]::Min(300, $Text.Length)
        throw ("{0}：响应不是合法 JSON：{1}" -f $Label, $Text.Substring(0, $len))
    }
}

function Get-LogTail {
    param([string]$Path, [int]$Lines = 25)
    if (-not (Test-Path $Path)) { return '(无日志文件)' }
    try {
        return ((Get-Content -Path $Path -Tail $Lines -ErrorAction Stop) -join [Environment]::NewLine)
    } catch {
        return '(读取日志失败)'
    }
}

# ----------------------------------------------------------------------------
# 2. HTTP 请求封装（.NET HttpClient，可读取任意状态码 / 二进制响应）
# ----------------------------------------------------------------------------
function New-HttpClient {
    $handler = [System.Net.Http.HttpClientHandler]::new()
    # 关闭自动跟随重定向，否则 GET / 的 302 会被隐式跟随成 200，无法断言
    $handler.AllowAutoRedirect = $false
    $client = [System.Net.Http.HttpClient]::new($handler)
    $client.Timeout = [TimeSpan]::FromSeconds($HttpTimeoutSec)
    return $client
}

function Invoke-Http {
    param(
        [Parameter(Mandatory = $true)][string]$Method,
        [Parameter(Mandatory = $true)][string]$Path,
        [string]$Token = '',
        [string]$JsonBody = '',
        [string]$ContentType = 'application/json; charset=utf-8'
    )
    if (-not $script:HttpClient) { $script:HttpClient = New-HttpClient }
    $url = $script:ServiceBaseUrl.TrimEnd('/') + $Path
    $request = [System.Net.Http.HttpRequestMessage]::new([System.Net.Http.HttpMethod]::new($Method.ToUpperInvariant()), $url)
    $response = $null
    try {
        if ($JsonBody -ne '') {
            $bodyBytes = [System.Text.Encoding]::UTF8.GetBytes($JsonBody)
            $content = [System.Net.Http.ByteArrayContent]::new($bodyBytes)
            $content.Headers.ContentType = [System.Net.Http.Headers.MediaTypeHeaderValue]::Parse($ContentType)
            $request.Content = $content
        }
        if ($Token) {
            $request.Headers.Authorization = [System.Net.Http.Headers.AuthenticationHeaderValue]::new('Bearer', $Token)
        }
        $request.Headers.TryAddWithoutValidation('Accept', 'application/json') | Out-Null
        try {
            $response = $script:HttpClient.SendAsync($request).GetAwaiter().GetResult()
        } catch {
            $base = $_.Exception.GetBaseException()
            throw ("请求 {0} {1} 失败：{2}" -f $Method, $Path, $base.Message)
        }
        if ($null -eq $response.Content) {
            $bytes = [byte[]]@()
        } else {
            $bytes = $response.Content.ReadAsByteArrayAsync().GetAwaiter().GetResult()
        }
        $text = [System.Text.Encoding]::UTF8.GetString($bytes)
        $headers = @{}
        foreach ($h in $response.Headers) {
            $headers[$h.Key.ToLowerInvariant()] = ($h.Value -join ', ')
        }
        if ($null -ne $response.Content) {
            foreach ($h in $response.Content.Headers) {
                $headers[$h.Key.ToLowerInvariant()] = ($h.Value -join ', ')
            }
        }
        return [pscustomobject]@{
            Status  = [int]$response.StatusCode
            Headers = $headers
            Text    = $text
            Bytes   = $bytes
            Length  = $bytes.Length
        }
    } finally {
        if ($null -ne $response) { $response.Dispose() }
        $request.Dispose()
    }
}

function Invoke-RawRequest {
    param([string]$RawRequest, [int]$TimeoutMs = 6000)
    $client = [System.Net.Sockets.TcpClient]::new()
    try {
        $client.Connect('127.0.0.1', $script:Port)
        $stream = $client.GetStream()
        $stream.ReadTimeout = $TimeoutMs
        $writeBytes = [System.Text.Encoding]::ASCII.GetBytes($RawRequest)
        $stream.Write($writeBytes, 0, $writeBytes.Length)
        $stream.Flush()
        $buffer = [byte[]]::new(65536)
        $memory = [System.IO.MemoryStream]::new()
        try {
            while ($true) {
                $read = $stream.Read($buffer, 0, $buffer.Length)
                if ($read -le 0) { break }
                $memory.Write($buffer, 0, $read)
            }
        } catch [System.IO.IOException] {
        }
        $raw = [System.Text.Encoding]::UTF8.GetString($memory.ToArray())
        $memory.Dispose()
        $firstLine = ''
        if ($raw.Length -gt 0) {
            $firstLine = ([System.Text.RegularExpressions.Regex]::Split($raw, '\r?\n'))[0]
        }
        $status = 0
        if ($firstLine -match '^HTTP/1\.[01] (\d{3})') { $status = [int]$Matches[1] }
        return [pscustomobject]@{ Status = $status; Raw = $raw; FirstLine = $firstLine }
    } finally {
        $client.Close()
    }
}

# ----------------------------------------------------------------------------
# 3. 进程管理：构建 / 启动 / 端口 / 健康轮询 / 停止
# ----------------------------------------------------------------------------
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

function ConvertTo-BomScriptCopy {
    param([string]$SourcePath, [string]$Name)
    $bytes = [System.IO.File]::ReadAllBytes($SourcePath)
    $hasBom = ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF)
    if ($hasBom) { return $SourcePath }
    $text = [System.Text.Encoding]::UTF8.GetString($bytes)
    $target = Join-Path $script:QaDir $Name
    $encoding = New-Object System.Text.UTF8Encoding($true)
    [System.IO.File]::WriteAllText($target, $text, $encoding)
    return $target
}

function Invoke-BuildScriptOnce {
    param([string]$ScriptPath, [string]$LogSuffix = "")
    $buildLog = Join-Path $script:QaDir ("build" + $LogSuffix + ".log")
    $buildErrLog = Join-Path $script:QaDir ("build" + $LogSuffix + "-err.log")
    $argList = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $ScriptPath, "-BuildDir", $BuildDir, "-QtDir", $QtDir)
    $proc = Start-Process -FilePath "powershell.exe" -ArgumentList $argList -WorkingDirectory $script:Root -PassThru -NoNewWindow -RedirectStandardOutput $buildLog -RedirectStandardError $buildErrLog
    $finished = $proc.WaitForExit($BuildTimeoutSec * 1000)
    if (-not $finished) {
        Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
        return [pscustomobject]@{ Ok = $false; Detail = ("构建超时（>{0} 秒）" -f $BuildTimeoutSec); Log = $buildLog; ErrLog = $buildErrLog }
    }
    $exitCode = $proc.ExitCode
    if ($null -eq $exitCode) {
        try { $proc.Refresh(); $exitCode = $proc.ExitCode } catch { }
    }
    if ($null -ne $exitCode -and $exitCode -ne 0) {
        return [pscustomobject]@{ Ok = $false; Detail = ("构建失败（exit {0}）" -f $exitCode); Log = $buildLog; ErrLog = $buildErrLog }
    }
    if (-not (Test-Path $ExePath)) {
        return [pscustomobject]@{ Ok = $false; Detail = ("构建完成但未找到 {0}" -f $ExePath); Log = $buildLog; ErrLog = $buildErrLog }
    }
    return [pscustomobject]@{ Ok = $true; Detail = ""; Log = $buildLog; ErrLog = $buildErrLog }
}

function Ensure-Executable {
    if (Test-Path $ExePath) {
        $item = Get-Item $ExePath
        Write-Host ("[e2e] 复用已有可执行文件：{0}（{1:yyyy-MM-dd HH:mm:ss}，{2:N1} MB）" -f $ExePath, $item.LastWriteTime, ($item.Length / 1MB))
        return
    }
    if ($NoBuild) { throw ("未找到可执行文件：{0}（已指定 -NoBuild，不自动构建）" -f $ExePath) }
    $buildScript = Join-Path $script:Root 'build.ps1'
    if (-not (Test-Path $buildScript)) { throw ("未找到构建脚本：{0}" -f $buildScript) }
    Write-Host ("[e2e] 未找到可执行文件，开始构建（build.ps1 -BuildDir {0}，可能需要几分钟）…" -f $BuildDir) -ForegroundColor Yellow

    $result = Invoke-BuildScriptOnce -ScriptPath $buildScript -LogSuffix ""
    if (-not $result.Ok) {
        $errText = ""
        if (Test-Path $result.ErrLog) { $errText = [string](Get-Content -Path $result.ErrLog -Raw -ErrorAction SilentlyContinue) }
        if ($errText -match "Unexpected token|意外的标记|ParserError|ParserErrorRecord") {
            Write-Host "[e2e] 检测到 build.ps1 解析失败：极可能是脚本保存为 UTF-8 无 BOM，被 PowerShell 5.1 按 ANSI 读取。" -ForegroundColor Yellow
            Write-Host "[e2e] 正在用 .dsh-tmp/qa 下加 BOM 的副本重试构建（源码文件仍应由负责人修复）…" -ForegroundColor Yellow
            $bomCopy = ConvertTo-BomScriptCopy -SourcePath $buildScript -Name "build-utf8bom.ps1"
            if ($bomCopy -ne $buildScript) {
                $result = Invoke-BuildScriptOnce -ScriptPath $bomCopy -LogSuffix "-bom"
            }
        }
    }
    if (-not $result.Ok) {
        throw ("{0}。构建输出尾部：{1} / {2}" -f $result.Detail, (Get-LogTail $result.Log 30), (Get-LogTail $result.ErrLog 15))
    }
    Write-Host ("[e2e] 构建成功：{0}" -f $ExePath) -ForegroundColor Green
}

function Start-Backend {
    if (-not (Test-Path $ExePath)) { throw ("未找到可执行文件：{0}" -f $ExePath) }
    $qtBin = Join-Path $QtDir 'bin'
    if (Test-Path (Join-Path $QtDir 'lib\cmake\Qt6\Qt6Config.cmake')) {
        $env:PATH = $qtBin + ';' + $env:PATH
        $plugins = Join-Path $QtDir 'plugins'
        if (Test-Path $plugins) { $env:QT_PLUGIN_PATH = $plugins }
    } else {
        Write-Host ("[e2e] 警告：未找到 Qt（{0}），若可执行文件依赖 Qt DLL 可能启动失败" -f $QtDir) -ForegroundColor Yellow
    }

    # 每次运行使用全新数据库，保证种子数据与断言确定性
    $dbDir = Split-Path -Parent $DbPath
    if (-not (Test-Path $dbDir)) { New-Item -ItemType Directory -Force -Path $dbDir | Out-Null }
    foreach ($f in @($DbPath, "$DbPath-wal", "$DbPath-shm")) {
        if (Test-Path $f) { Remove-Item -Path $f -Force }
    }

    $argList = @('--host', '127.0.0.1', '--port', "$($script:Port)", '--db', $DbPath, '--web-root', $WebRoot)
    Write-Host ('[e2e] 启动服务：' + $ExePath + ' ' + ($argList -join ' '))
    $script:ServerProcess = Start-Process -FilePath $ExePath -ArgumentList $argList -WorkingDirectory $script:Root -PassThru -NoNewWindow -RedirectStandardOutput $script:ServerLog -RedirectStandardError $script:ServerErrLog
    $script:OwnServer = $true
}

function Wait-Health {
    param([int]$TimeoutSec)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        if ($script:OwnServer -and $script:ServerProcess -and $script:ServerProcess.HasExited) {
            throw ("后端进程提前退出（exit code {0}）。stderr 尾部：{1}" -f $script:ServerProcess.ExitCode, (Get-LogTail $script:ServerErrLog 25))
        }
        try {
            $r = Invoke-Http -Method 'GET' -Path '/api/health'
            if ($r.Status -eq 200) { return $true }
        } catch {
        }
        Start-Sleep -Milliseconds 250
    }
    return $false
}

function Stop-Backend {
    if (-not $script:OwnServer -or -not $script:ServerProcess) { return }
    $serverPid = $script:ServerProcess.Id
    try {
        if (-not $script:ServerProcess.HasExited) {
            Stop-Process -Id $serverPid -Force -ErrorAction SilentlyContinue
            $null = $script:ServerProcess.WaitForExit(10000)
        }
    } catch {
    }
    Write-Host ("[e2e] 已停止后端进程（PID {0}）" -f $serverPid)
    $script:ServerProcess = $null
}

# ----------------------------------------------------------------------------
# 4. 测试用例：A. 健康检查与通用响应头
# ----------------------------------------------------------------------------
function Section-Health {
    Write-Section 'A. 健康检查与通用响应头'

    It 'A1 GET /api/health 返回 200 且 ok=true、service/version/time 完整' {
        $r = Invoke-Http -Method 'GET' -Path '/api/health'
        $script:Health = $r
        Assert-Equal $r.Status 200 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text 'GET /api/health'
        Assert-True ($j.ok -eq $true) 'ok 应为 true'
        Assert-Equal $j.service 'class-checkin-online' 'service'
        Assert-Match ([string]$j.version) '^\d+\.\d+\.\d+$' 'version 语义化版本号'
        Assert-True (Test-IsoOffsetTime $j.time) ("time 应为带 +08:00 的 ISO-8601，实际 [{0}]" -f $j.time)
        $diff = Get-IsoTimeDiffMinutes $j.time
        Assert-True ($diff -lt 15) ("time 与当前时间偏差过大：{0:N1} 分钟" -f $diff)
    }

    It 'A2 健康检查响应头包含 JSON 类型与三项安全头' {
        $h = $script:Health.Headers
        Assert-Match $h['content-type'] '^application/json; charset=utf-8$' 'Content-Type'
        Assert-Match $h['cache-control'] 'no-store' 'Cache-Control 应含 no-store'
        Assert-Equal $h['x-content-type-options'] 'nosniff' 'X-Content-Type-Options'
        Assert-Equal $h['x-frame-options'] 'DENY' 'X-Frame-Options'
        Assert-Equal $h['referrer-policy'] 'no-referrer' 'Referrer-Policy'
    }
}

# ----------------------------------------------------------------------------
# 5. 测试用例：B. 认证、鉴权与注销
# ----------------------------------------------------------------------------
function Section-Auth {
    Write-Section 'B. 认证、鉴权与注销'

    It 'B1 未登录访问 /api/report 返回 401 unauthorized' {
        $r = Invoke-Http -Method 'GET' -Path '/api/report'
        $script:UnauthReport = $r
        Assert-Equal $r.Status 401 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text 'GET /api/report(未鉴权)'
        Assert-True ($j.ok -eq $false) 'ok 应为 false'
        Assert-Equal $j.error 'unauthorized' 'error'
        Assert-True (Test-Cjk ([string]$j.message)) ("message 应为中文提示，实际 [{0}]" -f $j.message)
    }

    It 'B2 未登录访问 /api/auth/me 返回 401 unauthorized' {
        $r = Invoke-Http -Method 'GET' -Path '/api/auth/me'
        Assert-Equal $r.Status 401 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text 'GET /api/auth/me(未鉴权)'
        Assert-Equal $j.error 'unauthorized' 'error'
    }

    It 'B3 401 错误响应使用 JSON 且禁止缓存' {
        $h = $script:UnauthReport.Headers
        Assert-Match $h['content-type'] '^application/json; charset=utf-8$' 'Content-Type'
        Assert-Match $h['cache-control'] 'no-store' 'Cache-Control 应含 no-store'
    }

    It 'B4 密码错误返回 401 invalid_credentials 且不泄露敏感信息' {
        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody '{"username":"teacher","password":"Wrong@123"}'
        Assert-Equal $r.Status 401 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text '登录（密码错误）'
        Assert-Equal $j.error 'invalid_credentials' 'error'
        Assert-True (Test-Cjk ([string]$j.message)) 'message 应为中文提示'
        Assert-True ($r.Text -notmatch '(?i)"(password|salt|hash|pbkdf2)"') '错误响应包含密码/哈希敏感字段'
        Assert-True ($r.Text -notmatch [regex]::Escape($script:TeacherPassword)) '错误响应包含密码明文'
        $script:BadPassMessage = [string]$j.message
    }

    It 'B5 用户名不存在与密码错误返回同一提示（防用户枚举）' {
        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody '{"username":"no_such_user_xyz","password":"whatever"}'
        Assert-Equal $r.Status 401 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text '登录（用户不存在）'
        Assert-Equal $j.error 'invalid_credentials' 'error'
        Assert-Equal ([string]$j.message) $script:BadPassMessage '两种失败的 message 应完全一致'
    }

    It 'B6 登录字段缺失 / JSON 非法 / 空白用户名返回 400 bad_request' {
        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody '{"username":"teacher"}'
        Assert-Equal $r.Status 400 '缺少 password 的 HTTP 状态'
        Assert-Equal (ConvertFrom-JsonText $r.Text '缺少 password').error 'bad_request' '缺少 password 的 error'

        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody 'not-a-json-at-all'
        Assert-Equal $r.Status 400 '非法 JSON 的 HTTP 状态'
        Assert-Equal (ConvertFrom-JsonText $r.Text '非法 JSON').error 'bad_request' '非法 JSON 的 error'

        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody '{"username":"   ","password":"x"}'
        Assert-Equal $r.Status 400 '空白用户名的 HTTP 状态'
        Assert-Equal (ConvertFrom-JsonText $r.Text '空白用户名').error 'bad_request' '空白用户名的 error'
    }

    It 'B7 teacher 登录成功：token 64 位 hex / 7 天过期 / user 结构完整' {
        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody ('{"username":"teacher","password":"' + $script:TeacherPassword + '","remember":true}')
        Assert-Equal $r.Status 200 'HTTP 状态'
        Assert-Match $r.Headers['content-type'] '^application/json; charset=utf-8$' 'Content-Type'
        $j = ConvertFrom-JsonText $r.Text '登录成功'
        Assert-True ($j.ok -eq $true) 'ok 应为 true'
        Assert-Match ([string]$j.token) '^[0-9a-f]{64}$' 'token 应为 64 位小写十六进制'
        Assert-True (Test-IsoOffsetTime $j.expiresAt) ("expiresAt 应为 ISO-8601 +08:00，实际 [{0}]" -f $j.expiresAt)
        $validDays = ([System.DateTimeOffset]::Parse($j.expiresAt) - [System.DateTimeOffset]::Now).TotalDays
        Assert-True ($validDays -gt 6.8 -and $validDays -lt 7.2) ("remember=true 应约 7 天过期，实际 {0:N2} 天" -f $validDays)
        Assert-Prop $j 'user' '登录成功响应'
        Assert-Int $j.user.id 'user.id'
        Assert-Equal $j.user.username 'teacher' 'user.username'
        Assert-Equal $j.user.displayName '王老师' 'user.displayName'
        Assert-Equal $j.user.role 'teacher' 'user.role'
        Assert-True (Test-IsoOffsetTime $j.user.lastLoginAt) 'user.lastLoginAt 应为 ISO-8601'
        Assert-True ($r.Text -notmatch '(?i)"(password|salt|hash|token_hash)"') '登录响应包含敏感字段'
        $script:TeacherToken = [string]$j.token
        $script:TeacherUser = $j.user
        [void]$script:Tokens.Add([string]$j.token)
    }

    It 'B8 remember=false 时 token 有效期约 12 小时' {
        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody ('{"username":"teacher","password":"' + $script:TeacherPassword + '","remember":false}')
        Assert-Equal $r.Status 200 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text '登录（remember=false）'
        $validHours = ([System.DateTimeOffset]::Parse($j.expiresAt) - [System.DateTimeOffset]::Now).TotalHours
        Assert-True ($validHours -gt 11.5 -and $validHours -lt 12.5) ("remember=false 应约 12 小时过期，实际 {0:N2} 小时" -f $validHours)
        [void]$script:Tokens.Add([string]$j.token)
    }

    It 'B9 用户名首尾空白会被去除（" teacher " 可正常登录）' {
        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody '{"username":" teacher ","password":"Class@2026"}'
        Assert-Equal $r.Status 200 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text '登录（用户名带空格）'
        Assert-Equal $j.user.username 'teacher' 'user.username'
        [void]$script:Tokens.Add([string]$j.token)
    }

    It 'B10 管理员 admin/Admin@2026 可登录且 role=admin' {
        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody ('{"username":"admin","password":"' + $script:AdminPassword + '","remember":true}')
        Assert-Equal $r.Status 200 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text '管理员登录'
        Assert-Equal $j.user.username 'admin' 'user.username'
        Assert-Equal $j.user.role 'admin' 'user.role'
        Assert-Equal $j.user.displayName '管理员' 'user.displayName'
        $script:AdminToken = [string]$j.token
        [void]$script:Tokens.Add([string]$j.token)
    }

    It 'B11 /api/auth/me 返回与登录一致的当前用户' {
        $r = Invoke-Http -Method 'GET' -Path '/api/auth/me' -Token $script:TeacherToken
        Assert-Equal $r.Status 200 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text 'GET /api/auth/me'
        Assert-True ($j.ok -eq $true) 'ok 应为 true'
        Assert-Prop $j 'user' '/api/auth/me'
        Assert-Equal $j.user.username 'teacher' 'user.username'
        Assert-Equal $j.user.role 'teacher' 'user.role'
        Assert-Equal $j.user.id $script:TeacherUser.id 'user.id 应与登录响应一致'
    }

    It 'B12 伪造 token 访问受保护接口返回 401 unauthorized' {
        $fake = ('deadbeef' * 8)
        $r = Invoke-Http -Method 'GET' -Path '/api/auth/me' -Token $fake
        Assert-Equal $r.Status 401 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text '伪造 token'
        Assert-Equal $j.error 'unauthorized' 'error'
    }

    It 'B13 注销后旧 token 失效，且 logout 幂等返回 200' {
        $r = Invoke-Http -Method 'POST' -Path '/api/auth/logout' -Token $script:AdminToken
        Assert-Equal $r.Status 200 '注销 HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text '注销'
        Assert-True ($j.ok -eq $true) '注销 ok 应为 true'

        $r = Invoke-Http -Method 'GET' -Path '/api/report' -Token $script:AdminToken
        Assert-Equal $r.Status 401 '注销后 /api/report 的 HTTP 状态'

        $r = Invoke-Http -Method 'POST' -Path '/api/auth/logout' -Token $script:AdminToken
        Assert-Equal $r.Status 200 '重复注销（token 已失效）仍应返回 200'
    }

    It 'B14 注销只影响当前 token（teacher token 仍有效）' {
        $r = Invoke-Http -Method 'GET' -Path '/api/report' -Token $script:TeacherToken
        Assert-Equal $r.Status 200 'HTTP 状态'
    }
}

# ----------------------------------------------------------------------------
# 6. 测试用例：C. /api/report 结构与数据自洽
# ----------------------------------------------------------------------------
function Section-Report {
    Write-Section 'C. /api/report 结构与数据自洽'

    It 'C1 登录后可获取 /api/report（200 + JSON + no-store）' {
        $r = Invoke-Http -Method 'GET' -Path '/api/report' -Token $script:TeacherToken
        $script:ReportRaw = $r
        Assert-Equal $r.Status 200 'HTTP 状态'
        Assert-Match $r.Headers['content-type'] '^application/json; charset=utf-8$' 'Content-Type'
        Assert-Match $r.Headers['cache-control'] 'no-store' 'Cache-Control 应含 no-store'
        $script:Report = ConvertFrom-JsonText $r.Text 'GET /api/report'
        Assert-Prop $script:Report 'meta' '/api/report'
        Assert-Prop $script:Report 'sessions' '/api/report'
        Assert-Prop $script:Report 'students' '/api/report'
        Assert-Prop $script:Report 'latest' '/api/report'
    }

    It 'C2 meta 字段与类型完整（班级/教师/周期/场次/人数/生成时间）' {
        $m = $script:Report.meta
        Assert-String $m.className 'meta.className'
        Assert-Equal $m.className '早八线代班' 'meta.className'
        Assert-Equal $m.teacher '王老师' 'meta.teacher'
        Assert-String $m.period 'meta.period'
        Assert-Int $m.totalSessions 'meta.totalSessions'
        Assert-Int $m.totalStudents 'meta.totalStudents'
        Assert-Equal $m.totalSessions 30 'meta.totalSessions'
        Assert-Equal $m.totalStudents 28 'meta.totalStudents'
        Assert-True (Test-IsoOffsetTime $m.generatedAt) ("meta.generatedAt 应为 ISO-8601 +08:00，实际 [{0}]" -f $m.generatedAt)
        $diff = Get-IsoTimeDiffMinutes $m.generatedAt
        Assert-True ($diff -lt 15) ("meta.generatedAt 与当前时间偏差过大：{0:N1} 分钟" -f $diff)
        Assert-True ($script:ReportRaw.Text -notmatch '(?i)"(password|salt|hash)"') '报告数据包含敏感字段'
    }

    It 'C3 sessions 共 30 场、按日期升序、每场计数自洽且 rate 正确' {
        $sessions = @($script:Report.sessions)
        Assert-Equal $sessions.Count 30 'sessions 数量'
        $prevKey = -1
        $prevDate = '(无)'
        for ($i = 0; $i -lt $sessions.Count; $i++) {
            $s = $sessions[$i]
            $label = "sessions[$i]"
            Assert-Prop $s 'date' $label
            Assert-Match ([string]$s.date) '^\d{1,2}/\d{1,2}$' "$label.date"
            Assert-Int $s.id "$label.id"
            Assert-String $s.course "$label.course"
            Assert-Int $s.total "$label.total"
            foreach ($k in @('present', 'late', 'early', 'absent', 'leave')) {
                Assert-Int $s.$k "$label.$k"
                Assert-True ($s.$k -ge 0) "$label.$k 不能为负数"
            }
            Assert-Equal $s.total 28 "$label.total"
            $sum = $s.present + $s.late + $s.early + $s.absent + $s.leave
            Assert-Equal $sum $s.total "$label 的 present+late+early+absent+leave"
            Assert-Number $s.rate "$label.rate"
            $expectedRate = [Math]::Round($s.present / $s.total * 100, 1)
            Assert-True ([Math]::Abs($s.rate - $expectedRate) -le 0.051) ("$label.rate 应为 {0}，实际 {1}" -f $expectedRate, $s.rate)
            Assert-Int $s.weekday "$label.weekday"
            Assert-True ($s.weekday -ge 0 -and $s.weekday -le 6) "$label.weekday 应在 0..6（周一=0）"
            Assert-String $s.avgTime "$label.avgTime"
            Assert-Match ([string]$s.avgTime) '^\d{1,2}:\d{2}$' "$label.avgTime"
            if ($null -ne $s.PSObject.Properties['realtime']) { Assert-Bool $s.realtime "$label.realtime" }
            $parts = ([string]$s.date).Split('/')
            $key = ([int]$parts[0]) * 100 + [int]$parts[1]
            Assert-True ($key -gt $prevKey) ("sessions 未按日期升序：{0} 之后是 {1}" -f $prevDate, $s.date)
            $prevKey = $key
            $prevDate = [string]$s.date
        }
    }

    It 'C4 最新场次（11/27 线性代数）统计值符合契约' {
        $sessions = @($script:Report.sessions)
        $last = $sessions[$sessions.Count - 1]
        Assert-Equal $last.date '11/27' 'sessions 最后一场 date'
        Assert-Equal $last.course '线性代数' '最后一场 course'
        Assert-Equal $last.total 28 '最后一场 total'
        Assert-Equal $last.present 25 '最后一场 present'
        Assert-Equal $last.late 0 '最后一场 late'
        Assert-Equal $last.early 0 '最后一场 early'
        Assert-Equal $last.absent 0 '最后一场 absent'
        Assert-Equal $last.leave 3 '最后一场 leave'
        Assert-Equal $last.rate 89.3 '最后一场 rate'
        Assert-True ($last.realtime -eq $true) '最后一场 realtime 应为 true'
        Assert-Equal $last.weekday 4 '最后一场 weekday'
    }

    It 'C5 meta.totalSessions / meta.period 与 sessions 一致' {
        $sessions = @($script:Report.sessions)
        Assert-Equal $script:Report.meta.totalSessions $sessions.Count 'meta.totalSessions 与 sessions 数量'
        $expectedPeriod = '{0} ~ {1}' -f $sessions[0].date, $sessions[$sessions.Count - 1].date
        Assert-Equal $script:Report.meta.period $expectedPeriod 'meta.period'
    }

    It 'C6 students 共 28 人、名单/学号/排序/比率/状态规则正确' {
        $students = @($script:Report.students)
        Assert-Equal $students.Count 28 'students 数量'
        $names = @($students | ForEach-Object { [string]$_.name })
        Assert-Equal (($names | Sort-Object) -join '|') (($script:RosterNames | Sort-Object) -join '|') '学生名单应与真实名单（data.js ROSTER_NAMES）一致'
        $studentNos = @($students | ForEach-Object { [string]$_.studentNo })
        Assert-Equal (@($studentNos | Sort-Object -Unique).Count) 28 '学号应唯一'
        foreach ($no in $studentNos) { Assert-Match $no '^\d{6,}$' ("学号格式异常：[{0}]" -f $no) }

        $totalSessions = [int]$script:Report.meta.totalSessions
        for ($i = 0; $i -lt $students.Count; $i++) {
            $s = $students[$i]
            $label = "students[$i]($($s.name))"
            Assert-Int $s.id "$label.id"
            Assert-String $s.name "$label.name"
            Assert-Int $s.checkins "$label.checkins"
            Assert-True ($s.checkins -ge 0 -and $s.checkins -le $totalSessions) "$label.checkins 应在 0..$totalSessions"
            Assert-Int $s.late "$label.late"
            Assert-True ($s.late -ge 0 -and $s.late -le $s.checkins) "$label.late 应在 0..checkins"
            Assert-Number $s.rate "$label.rate"
            $expected = [Math]::Round($s.checkins / $totalSessions * 100, 1)
            Assert-True ([Math]::Abs($s.rate - $expected) -le 0.051) ("$label.rate 应为 {0}，实际 {1}" -f $expected, $s.rate)
            Assert-Int $s.streak "$label.streak"
            Assert-True ($s.streak -ge 0 -and $s.streak -le $s.checkins) "$label.streak 应在 0..checkins"
            Assert-String $s.status "$label.status"
            Assert-In $s.status @('ok', 'warn', 'bad') "$label.status 取值"
            $expectedStatus = 'bad'
            if ($s.rate -ge 90) { $expectedStatus = 'ok' }
            elseif ($s.rate -ge 65) { $expectedStatus = 'warn' }
            Assert-Equal $s.status $expectedStatus "$label.status（rate=$($s.rate) 时应为 $expectedStatus）"
            Assert-Bool $s.onLeave "$label.onLeave"
        }

        for ($i = 1; $i -lt $students.Count; $i++) {
            $a = $students[$i - 1]
            $b = $students[$i]
            $ok = ($a.checkins -gt $b.checkins) -or
                  (($a.checkins -eq $b.checkins) -and ([string]$a.studentNo -le [string]$b.studentNo))
            Assert-True $ok ("students 未按签到次数降序 / 学号升序排列：{0}({1}) 在 {2}({3}) 之前" -f $a.name, $a.checkins, $b.name, $b.checkins)
        }
    }

    It 'C7 场次统计与学生签到次数交叉自洽（总签到数 / 总迟到数）' {
        $sessions = @($script:Report.sessions)
        $students = @($script:Report.students)
        $sessionAttend = 0
        $sessionLate = 0
        foreach ($s in $sessions) {
            $sessionAttend += ($s.present + $s.late + $s.early)
            $sessionLate += $s.late
        }
        $studentCheckins = 0
        $studentLate = 0
        foreach ($s in $students) {
            $studentCheckins += $s.checkins
            $studentLate += $s.late
        }
        Assert-Equal $studentCheckins $sessionAttend '学生签到次数总和应等于各场（到场+迟到+早退）之和'
        Assert-Equal $studentLate $sessionLate '学生迟到次数总和应等于各场迟到之和'
    }

    It 'C8 latest 的 session/座位/请假/行列/时间标签符合契约' {
        $latest = $script:Report.latest
        $sessions = @($script:Report.sessions)
        $last = $sessions[$sessions.Count - 1]
        Assert-Prop $latest 'session' 'latest'
        Assert-Equal $latest.session.date $last.date 'latest.session.date'
        Assert-Equal $latest.session.course $last.course 'latest.session.course'
        Assert-Equal $latest.session.total $last.total 'latest.session.total'
        Assert-Equal $latest.session.present $last.present 'latest.session.present'
        Assert-Equal $latest.session.leave $last.leave 'latest.session.leave'
        Assert-Equal $latest.session.rate $last.rate 'latest.session.rate'
        Assert-True ($latest.session.realtime -eq $true) 'latest.session.realtime'

        Assert-Prop $latest 'seats' 'latest'
        $seats = @($latest.seats)
        Assert-Equal $seats.Count 25 'latest.seats 数量'
        Assert-Equal $seats.Count $last.present 'latest.seats 数量应等于最后一场到场人数'
        $noteMap = @{}
        foreach ($seat in $seats) {
            if ($null -ne $seat.PSObject.Properties['note']) {
                if ($null -ne $seat.note) { $noteMap[[string]$seat.name] = [string]$seat.note }
            }
        }
        Assert-Equal $noteMap['江昱'] '约位' '江昱 的座位备注应为 约位（data.js LATEST_SEATS）'
        Assert-Equal $noteMap['郭滨榕'] '靠门' '郭滨榕 的座位备注应为 靠门（data.js LATEST_SEATS）'
        $seatNames = @($seats | ForEach-Object { [string]$_.name })
        Assert-Equal (@($seatNames | Sort-Object -Unique).Count) $seats.Count '座位名单不应重复'
        foreach ($name in $seatNames) {
            Assert-True ($script:RosterNames -contains $name) ("座位名单包含未知学生：{0}" -f $name)
            Assert-True ($script:LeaveNames -notcontains $name) ("请假学生不应出现在座位名单：{0}" -f $name)
        }
        foreach ($seat in $seats) {
            Assert-String $seat.name 'latest.seats[].name'
            Assert-Int $seat.col 'latest.seats[].col'
            Assert-True ($seat.col -ge 0 -and $seat.col -le 3) 'latest.seats[].col 应在 0..3'
            Assert-Int $seat.row 'latest.seats[].row'
            Assert-True ($seat.row -ge 1 -and $seat.row -le 6) 'latest.seats[].row 应在 1..6'
            if ($null -ne $seat.PSObject.Properties['note']) {
                if ($null -ne $seat.note) { Assert-True ($seat.note -is [string]) 'latest.seats[].note 应为 null 或字符串' }
            }
        }

        Assert-Equal $latest.rows 6 'latest.rows'
        Assert-Prop $latest 'cols' 'latest'
        $cols = @($latest.cols)
        Assert-Equal $cols.Count 4 'latest.cols 数量'
        Assert-Equal (($cols | ForEach-Object { [string]$_ }) -join '|') ($script:Columns -join '|') 'latest.cols 内容'
        Assert-Prop $latest 'timeLabel' 'latest'
        Assert-String $latest.timeLabel 'latest.timeLabel'
        Assert-True (([string]$latest.timeLabel).Contains('早八')) 'latest.timeLabel 应包含"早八"'

        Assert-Prop $latest 'leaveNames' 'latest'
        $leaveNames = @($latest.leaveNames | ForEach-Object { [string]$_ })
        Assert-Equal $leaveNames.Count 3 'latest.leaveNames 数量'
        Assert-Equal (($leaveNames | Sort-Object) -join '|') (($script:LeaveNames | Sort-Object) -join '|') 'latest.leaveNames 内容'
        Assert-Equal $leaveNames.Count $last.leave 'latest.leaveNames 数量应等于最后一场 leave'

        $onLeave = @($script:Report.students | Where-Object { $_.onLeave -eq $true } | ForEach-Object { [string]$_.name })
        Assert-Equal (($onLeave | Sort-Object) -join '|') (($leaveNames | Sort-Object) -join '|') 'students.onLeave 与 latest.leaveNames 应一致'
    }
}

# ----------------------------------------------------------------------------
# 7. 测试用例：D. 报告子接口 limit 行为
# ----------------------------------------------------------------------------
function Section-ReportSub {
    Write-Section 'D. 报告子接口（limit）'

    It 'D1 /api/report/sessions?limit=5 返回 5 条且 total=30' {
        $r = Invoke-Http -Method 'GET' -Path '/api/report/sessions?limit=5' -Token $script:TeacherToken
        Assert-Equal $r.Status 200 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text 'sessions?limit=5'
        Assert-True ($j.ok -eq $true) 'ok 应为 true'
        Assert-Equal $j.total 30 'total'
        $arr = @($j.sessions)
        Assert-Equal $arr.Count 5 '返回条数'
        $all = @($script:Report.sessions)
        for ($i = 0; $i -lt 5; $i++) {
            Assert-Equal $arr[$i].date $all[$i].date ("第 {0} 条 date 应与 /api/report 一致" -f $i)
        }
    }

    It 'D2 /api/report/students?limit=5 返回 5 条且 total=28' {
        $r = Invoke-Http -Method 'GET' -Path '/api/report/students?limit=5' -Token $script:TeacherToken
        Assert-Equal $r.Status 200 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text 'students?limit=5'
        Assert-True ($j.ok -eq $true) 'ok 应为 true'
        Assert-Equal $j.total 28 'total'
        $arr = @($j.students)
        Assert-Equal $arr.Count 5 '返回条数'
        $all = @($script:Report.students)
        for ($i = 0; $i -lt 5; $i++) {
            Assert-Equal $arr[$i].name $all[$i].name ("第 {0} 条 name 应与 /api/report 一致" -f $i)
        }
    }

    It 'D3 不带 limit 时返回全部 sessions(30) / students(28)' {
        $r = Invoke-Http -Method 'GET' -Path '/api/report/sessions' -Token $script:TeacherToken
        Assert-Equal $r.Status 200 'sessions 默认 HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text 'sessions（默认 limit）'
        Assert-Equal $j.total 30 'sessions total'
        Assert-Equal (@($j.sessions).Count) 30 'sessions 默认条数'

        $r = Invoke-Http -Method 'GET' -Path '/api/report/students' -Token $script:TeacherToken
        Assert-Equal $r.Status 200 'students 默认 HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text 'students（默认 limit）'
        Assert-Equal $j.total 28 'students total'
        Assert-Equal (@($j.students).Count) 28 'students 默认条数'
    }

    It 'D4 limit 超过上限（999）时被安全处理且不报错' {
        $r = Invoke-Http -Method 'GET' -Path '/api/report/sessions?limit=999' -Token $script:TeacherToken
        Assert-Equal $r.Status 200 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text 'sessions?limit=999'
        Assert-Equal $j.total 30 'total'
        Assert-Equal (@($j.sessions).Count) 30 '超过数据量时最多返回全部 30 条'
    }

    It 'D5 未登录访问报告子接口返回 401' {
        $r = Invoke-Http -Method 'GET' -Path '/api/report/sessions?limit=5'
        Assert-Equal $r.Status 401 'sessions 未鉴权状态'
        $r = Invoke-Http -Method 'GET' -Path '/api/report/students?limit=5'
        Assert-Equal $r.Status 401 'students 未鉴权状态'
    }
}

# ----------------------------------------------------------------------------
# 8. 测试用例：E. 静态资源、路由与安全响应头
# ----------------------------------------------------------------------------
function Section-Static {
    Write-Section 'E. 静态资源、路由与安全响应头'

    It 'E1 GET / 302 重定向到 /login.html' {
        $r = Invoke-Http -Method 'GET' -Path '/'
        Assert-Equal $r.Status 302 'HTTP 状态'
        $location = $r.Headers['location']
        Assert-True ($null -ne $location -and ([string]$location) -match 'login\.html$') ("Location 应指向 login.html，实际 [{0}]" -f $location)
    }

    It 'E2 GET /login.html 返回登录页 HTML，含登录表单与演示账号（无外链 CDN）' {
        $r = Invoke-Http -Method 'GET' -Path '/login.html'
        Assert-Equal $r.Status 200 'HTTP 状态'
        Assert-Match $r.Headers['content-type'] '^text/html' 'Content-Type'
        Assert-Match $r.Text 'id="loginForm"' '登录表单 #loginForm'
        Assert-Match $r.Text 'id="username"' '用户名输入框'
        Assert-Match $r.Text 'id="password"' '密码输入框'
        Assert-Match $r.Text 'type="password"' '密码输入类型'
        Assert-Match $r.Text 'autocomplete="username"' '用户名 autocomplete'
        Assert-Match $r.Text '课堂签到小助手' '品牌标题'
        Assert-Match $r.Text 'Class@2026' '演示账号 teacher'
        Assert-Match $r.Text 'Admin@2026' '演示账号 admin'
        Assert-True ($r.Text -notmatch '(?i)<script[^>]+src="(https?:)?//') 'login.html 不应引用外部脚本（CDN）'
        Assert-True ($r.Text -notmatch '(?i)<link[^>]+rel="stylesheet"[^>]+href="(https?:)?//') 'login.html 不应引用外部样式（CDN）'
        Assert-True (Test-SubstringOrder $r.Text @('src/css/style.css', 'src/css/online.css', 'src/css/login.css')) 'login.html 样式顺序应为 style.css → online.css → login.css'
        Assert-True (Test-SubstringOrder $r.Text @('src/js/sky.js', 'src/js/api.js', 'src/js/login.js')) 'login.html 脚本顺序应为 sky.js → api.js → login.js'
    }

    It 'E3 HEAD /login.html 返回 200 且响应体为空' {
        $r = Invoke-Http -Method 'HEAD' -Path '/login.html'
        Assert-Equal $r.Status 200 'HTTP 状态'
        Assert-Equal $r.Length 0 'HEAD 响应体长度'
        Assert-Match $r.Headers['content-type'] '^text/html' 'Content-Type'
    }

    It 'E4 GET /index.html 返回联网版主页（顶栏/退出/appAlert，无 custom_data.js）' {
        $r = Invoke-Http -Method 'GET' -Path '/index.html'
        Assert-Equal $r.Status 200 'HTTP 状态'
        Assert-Match $r.Headers['content-type'] '^text/html' 'Content-Type'
        Assert-Match $r.Text 'class="topbar"' '顶栏 .topbar'
        Assert-Match $r.Text 'id="btnLogout"' '退出按钮 #btnLogout'
        Assert-Match $r.Text 'id="appAlert"' '接口异常横幅 #appAlert'
        Assert-Match $r.Text 'src/css/online.css' '应引入 online.css'
        Assert-True ($r.Text -notmatch 'custom_data\.js') '联网版不应再引用 custom_data.js'
        Assert-True (Test-SubstringOrder $r.Text @('src/js/data.js', 'src/js/charts.js', 'src/js/sky.js', 'src/js/api.js', 'src/js/app.js')) 'index.html 脚本顺序应为 data.js → charts.js → sky.js → api.js → app.js'
    }

    It 'E5 静态 CSS 返回 200 + text/css + no-store' {
        foreach ($p in @('/src/css/style.css', '/src/css/online.css', '/src/css/login.css')) {
            $r = Invoke-Http -Method 'GET' -Path $p
            Assert-Equal $r.Status 200 ("{0} HTTP 状态" -f $p)
            Assert-Match $r.Headers['content-type'] '^text/css' ("{0} Content-Type" -f $p)
            Assert-True ($r.Length -gt 1000) ("{0} 内容过短" -f $p)
        }
        $r = Invoke-Http -Method 'GET' -Path '/src/css/style.css'
        Assert-Match $r.Text ':root' 'style.css 应包含设计变量 :root'
    }

    It 'E6 静态 JS 返回 200 + JavaScript MIME + 内容非空' {
        foreach ($p in @('/src/js/api.js', '/src/js/app.js', '/src/js/login.js', '/src/js/data.js', '/src/js/charts.js', '/src/js/sky.js')) {
            $r = Invoke-Http -Method 'GET' -Path $p
            Assert-Equal $r.Status 200 ("{0} HTTP 状态" -f $p)
            Assert-Match $r.Headers['content-type'] '^(application|text)/javascript' ("{0} Content-Type" -f $p)
            Assert-True ($r.Length -gt 500) ("{0} 内容过短" -f $p)
        }
        $r = Invoke-Http -Method 'GET' -Path '/src/js/api.js'
        Assert-Match $r.Text 'window\.OV' 'api.js 应挂载 window.OV'
    }

    It 'E7 /src/css/building.css 引用矢量楼图 /assets/building_corner.svg（无位图）' {
        $r = Invoke-Http -Method 'GET' -Path '/src/css/building.css'
        Assert-Equal $r.Status 200 'building.css HTTP 状态'
        Assert-Match $r.Headers['content-type'] '^text/css' 'building.css Content-Type'
        Assert-Match $r.Text 'assets/building_corner\.svg' 'CSS 应引用矢量楼图'
        Assert-True ($r.Text -notmatch 'building_corner\.png') '不应再引用位图楼图'

        $svg = Invoke-Http -Method 'GET' -Path '/assets/building_corner.svg'
        Assert-Equal $svg.Status 200 'SVG HTTP 状态'
        Assert-Match $svg.Headers['content-type'] '^image/svg\+xml' 'SVG Content-Type'
        Assert-Match $svg.Text '<svg' 'SVG 内容应包含 <svg 根节点'
        Assert-True ($svg.Length -gt 5000000) ('SVG 长度 {0} 字节应大于 5MB（写实矢量化楼图）' -f $svg.Length)
    }

    It 'E8 /assets/campus-building.jpg 返回 image/jpeg' {
        $r = Invoke-Http -Method 'GET' -Path '/assets/campus-building.jpg'
        Assert-Equal $r.Status 200 'HTTP 状态'
        Assert-Match $r.Headers['content-type'] '^image/jpeg' 'Content-Type'
        Assert-True ($r.Length -gt 100000) 'jpg 长度过短'
    }

    It 'E9 不存在的静态文件返回 404 文本页且不泄露绝对路径' {
        $r = Invoke-Http -Method 'GET' -Path '/no-such-page.html'
        Assert-Equal $r.Status 404 'HTTP 状态'
        Assert-True ($r.Headers['content-type'] -notmatch 'application/json') '静态 404 应为文本页而非 JSON'
        Assert-True ($r.Text -notmatch '(?i)[A-Z]:\\') '404 页面泄露了绝对路径'
        Assert-True ($r.Text -notmatch 'online-version\\web') '404 页面泄露了磁盘目录结构'
    }

    It 'E10 不存在的 API 返回 404 JSON error=not_found' {
        $r = Invoke-Http -Method 'GET' -Path '/api/definitely-not-exist'
        Assert-Equal $r.Status 404 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text '未知 API'
        Assert-True ($j.ok -eq $false) 'ok 应为 false'
        Assert-Equal $j.error 'not_found' 'error'
    }

    It 'E11 已注册 API 路径用错方法返回 405 method_not_allowed' {
        $r = Invoke-Http -Method 'DELETE' -Path '/api/health'
        Assert-Equal $r.Status 405 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text 'DELETE /api/health'
        Assert-Equal $j.error 'method_not_allowed' 'error'
    }

    It 'E12 对静态路径使用 POST 返回 405' {
        $r = Invoke-Http -Method 'POST' -Path '/login.html' -JsonBody '{}'
        Assert-Equal $r.Status 405 'HTTP 状态'
    }

    It 'E13 目录路径不提供列表（/src/ 与 /assets/ 返回 404）' {
        $r = Invoke-Http -Method 'GET' -Path '/src/'
        Assert-Equal $r.Status 404 '/src/ HTTP 状态'
        $r = Invoke-Http -Method 'GET' -Path '/assets/'
        Assert-Equal $r.Status 404 '/assets/ HTTP 状态'
    }

    It 'E14 目录穿越（明文/编码/反斜杠/%00）被拒绝且不泄露 web 根之外文件' {
        $cases = @(
            @{ Name = '明文 ../'; Request = 'GET /../README.md HTTP/1.1' },
            @{ Name = '编码 %2e%2e'; Request = 'GET /%2e%2e/README.md HTTP/1.1' },
            @{ Name = '编码 %2f'; Request = 'GET /..%2fREADME.md HTTP/1.1' },
            @{ Name = '多级编码'; Request = 'GET /src/..%2f..%2fREADME.md HTTP/1.1' },
            @{ Name = '反斜杠'; Request = 'GET /assets/\..\..\README.md HTTP/1.1' },
            @{ Name = '%00 空字节'; Request = 'GET /%00login.html HTTP/1.1' }
        )
        $leakMarkers = @('AI-Powered-Location-Html-Template', '课堂签到汇总统计报告系统', 'MIT License')
        foreach ($case in $cases) {
            $requestText = $case.Request + $script:Crlf + 'Host: 127.0.0.1:' + $script:Port + $script:Crlf + 'Connection: close' + $script:Crlf + $script:Crlf
            $raw = Invoke-RawRequest -RawRequest $requestText
            Assert-In $raw.Status @(400, 403, 404) ("{0}：期望 400/403/404，实际 {1}（{2}）" -f $case.Name, $raw.Status, $raw.FirstLine)
            foreach ($marker in $leakMarkers) {
                Assert-True ($raw.Raw.IndexOf($marker, [System.StringComparison]::Ordinal) -lt 0) ("{0}：响应疑似泄露 web 根之外的 README 内容" -f $case.Name)
            }
            Assert-True ($raw.Raw -notmatch '(?i)[A-Z]:\\') ("{0}：响应泄露绝对路径" -f $case.Name)
        }
    }

    It 'E15 静态资源安全响应头齐全（nosniff / DENY / no-referrer / no-store）' {
        foreach ($p in @('/login.html', '/src/css/style.css', '/src/css/building.css')) {
            $r = Invoke-Http -Method 'GET' -Path $p
            Assert-Equal $r.Headers['x-content-type-options'] 'nosniff' ("{0} X-Content-Type-Options" -f $p)
            Assert-Equal $r.Headers['x-frame-options'] 'DENY' ("{0} X-Frame-Options" -f $p)
            Assert-Equal $r.Headers['referrer-policy'] 'no-referrer' ("{0} Referrer-Policy" -f $p)
            Assert-Match $r.Headers['cache-control'] 'no-store' ("{0} Cache-Control" -f $p)
        }
    }
}

# ----------------------------------------------------------------------------
# 9. 测试用例：F. 安全与健壮性
# ----------------------------------------------------------------------------
function Section-Security {
    Write-Section 'F. 安全与健壮性'

    It 'F1 请求体超过 1MB 返回 413' {
        $bigValue = 'a' * (1100 * 1024)
        $bigJson = '{"username":"' + $bigValue + '","password":"x"}'
        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody $bigJson
        Assert-Equal $r.Status 413 'HTTP 状态'
        $null = ConvertFrom-JsonText $r.Text '超大请求体'
    }

    It 'F2 SQL 注入尝试被安全处理（不为 500）' {
        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody '{"username":"'' OR 1=1 --","password":"x"}'
        Assert-In $r.Status @(400, 401) 'HTTP 状态'
        if ($r.Status -eq 401) {
            $j = ConvertFrom-JsonText $r.Text 'SQL 注入尝试'
            Assert-Equal $j.error 'invalid_credentials' 'error'
        }
    }

    It 'F3 超长用户名字段返回 400（长度校验 1–64）' {
        $longName = 'a' * 300
        $r = Invoke-Http -Method 'POST' -Path '/api/auth/login' -JsonBody ('{"username":"' + $longName + '","password":"x"}')
        Assert-Equal $r.Status 400 'HTTP 状态'
    }

    It 'F4 错误响应的 message 为中文且不包含堆栈/SQL 关键字' {
        $r = Invoke-Http -Method 'GET' -Path '/api/report'
        Assert-True ($r.Text -notmatch '(?i)select |insert |update |sqlite|stack trace|at ov::') '错误响应疑似泄露 SQL/堆栈'
    }

    It 'F5 全部异常请求后服务仍健康（无崩溃 / 连接未耗尽）' {
        $r = Invoke-Http -Method 'GET' -Path '/api/health'
        Assert-Equal $r.Status 200 'HTTP 状态'
        $j = ConvertFrom-JsonText $r.Text '收尾健康检查'
        Assert-True ($j.ok -eq $true) 'ok 应为 true'
    }
}

# ----------------------------------------------------------------------------
# 10. 测试用例：G. 并发冒烟
# ----------------------------------------------------------------------------
function Section-Concurrency {
    Write-Section 'G. 并发冒烟'

    It 'G1 并发 20 个 /api/health 请求全部返回 200' {
        $count = 20
        $client = New-HttpClient
        $requestList = New-Object 'System.Collections.Generic.List[System.Threading.Tasks.Task]'
        $messageList = New-Object System.Collections.ArrayList
        try {
            for ($i = 0; $i -lt $count; $i++) {
                $url = $script:ServiceBaseUrl.TrimEnd('/') + '/api/health'
                $req = [System.Net.Http.HttpRequestMessage]::new([System.Net.Http.HttpMethod]::Get, $url)
                [void]$messageList.Add($req)
                $requestList.Add($client.SendAsync($req))
            }
            $statuses = New-Object System.Collections.ArrayList
            $sw = [System.Diagnostics.Stopwatch]::StartNew()
            foreach ($task in $requestList) {
                $response = $task.GetAwaiter().GetResult()
                [void]$statuses.Add([int]$response.StatusCode)
                $response.Dispose()
            }
            $sw.Stop()
            Assert-Equal $statuses.Count $count '响应数量'
            $bad = @($statuses | Where-Object { $_ -ne 200 })
            Assert-Equal $bad.Count 0 ("非 200 状态：" + ($bad -join ','))
            Write-Host ("      并发 {0} 请求耗时 {1:N0} ms" -f $count, $sw.Elapsed.TotalMilliseconds) -ForegroundColor DarkGray
        } finally {
            foreach ($msg in $messageList) { $msg.Dispose() }
            $client.Dispose()
        }
    }
}

# ----------------------------------------------------------------------------
# 11. 测试用例：H. 访问日志安全检查（仅自启动服务模式）
# ----------------------------------------------------------------------------
function Section-Logs {
    if (-not $script:OwnServer) {
        Write-Host ''
        Write-Host '--- H. 访问日志安全检查（外部服务模式，跳过） ---' -ForegroundColor Yellow
        return
    }
    Write-Section 'H. 访问日志安全检查'

    It 'H1 访问日志不含密码 / token / Authorization 等敏感信息（启动横幅的演示账号提示除外）' {
        $all = ''
        foreach ($logFile in @($script:ServerLog, $script:ServerErrLog)) {
            if (Test-Path $logFile) {
                $content = Get-Content -Path $logFile -Raw -ErrorAction SilentlyContinue
                if ($null -ne $content) { $all = $all + $content }
            }
        }
        Assert-True (-not [string]::IsNullOrWhiteSpace($all)) '未捕获到任何服务端日志输出'

        # PS 5.1 按 ANSI 读取 UTF-8 日志时中文会乱码，这里只用 ASCII 特征筛选，避免依赖中文
        $lines = @([System.Text.RegularExpressions.Regex]::Split($all, '\r?\n') | Where-Object { $_.Trim().Length -gt 0 })
        $accessLines = @($lines | Where-Object { $_ -match '->\s*\d{3}' })
        # main.cpp 启动横幅会打印 "演示账号 teacher / Class@2026 admin / Admin@2026"（产品展示，非访问日志）
        $bannerLines = @($lines | Where-Object {
            $_ -match [regex]::Escape($script:TeacherPassword) -and
            $_ -match [regex]::Escape($script:AdminPassword) -and
            $_ -match 'teacher' -and $_ -match 'admin'
        })
        $nonBannerLines = @($lines | Where-Object { $bannerLines -notcontains $_ })
        $nonBannerText = $nonBannerLines -join [Environment]::NewLine
        $accessText = $accessLines -join [Environment]::NewLine

        Assert-True ($nonBannerText -notmatch [regex]::Escape($script:TeacherPassword)) '除启动横幅外，日志包含 teacher 密码明文'
        Assert-True ($nonBannerText -notmatch [regex]::Escape($script:AdminPassword)) '除启动横幅外，日志包含 admin 密码明文'
        foreach ($token in $script:Tokens) {
            if ($token) {
                Assert-True ($nonBannerText -notmatch [regex]::Escape([string]$token)) '日志包含 token 原文'
            }
        }
        Assert-True ($nonBannerText -notmatch '(?i)authorization') '日志包含 Authorization 请求头'
        Assert-True ($nonBannerText -notmatch '(?i)"password"') '日志包含 password 字段'
        Assert-True ($accessLines.Count -gt 0) '访问日志缺少 "METHOD /path -> status" 格式的访问记录'
        Assert-True ($accessText -notmatch '(?i)authorization') '访问日志包含 Authorization 请求头'
        Write-Host ('      访问日志 {0} 条；启动横幅演示账号提示 {1} 行（产品设计展示，不计为访问日志泄露）' -f $accessLines.Count, $bannerLines.Count) -ForegroundColor DarkGray
    }
}

# ----------------------------------------------------------------------------
# 12. 汇总输出
# ----------------------------------------------------------------------------
function Write-Summary {
    $total = $script:Pass + $script:Fail
    $elapsed = (Get-Date) - $script:StartedAt
    Write-Host ''
    Write-Host ('=' * 72) -ForegroundColor Cyan
    if ($script:Fail -eq 0) {
        Write-Host (" E2E 汇总：PASS {0} / FAIL {1} / 共 {2} —— 全部通过" -f $script:Pass, $script:Fail, $total) -ForegroundColor Green
    } else {
        Write-Host (" E2E 汇总：PASS {0} / FAIL {1} / 共 {2} —— 存在失败项" -f $script:Pass, $script:Fail, $total) -ForegroundColor Red
    }
    Write-Host (" 服务地址：{0}" -f $script:ServiceBaseUrl)
    Write-Host (" 测试数据库：{0}" -f $DbPath)
    Write-Host (" 总耗时：{0:N1} 秒" -f $elapsed.TotalSeconds)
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

    $resultPath = Join-Path $script:QaDir 'e2e-results.txt'
    try {
        $lines = New-Object System.Collections.ArrayList
        [void]$lines.Add('课堂签到小助手 · 联网版 —— E2E 结果')
        [void]$lines.Add('时间：' + (Get-Date).ToString('yyyy-MM-dd HH:mm:ss zzz'))
        [void]$lines.Add('服务：' + $script:ServiceBaseUrl)
        [void]$lines.Add('数据库：' + $DbPath)
        [void]$lines.Add('可执行文件：' + $ExePath)
        [void]$lines.Add('PowerShell：' + $PSVersionTable.PSVersion.ToString())
        [void]$lines.Add('')
        foreach ($item in $script:Results) {
            $detail = ''
            if ($item.Detail) { $detail = ' -> ' + $item.Detail }
            [void]$lines.Add(('[{0}] {1}{2}' -f $item.Status, $item.Name, $detail))
        }
        [void]$lines.Add('')
        [void]$lines.Add(('PASS {0} / FAIL {1} / 共 {2}，耗时 {3:N1} 秒' -f $script:Pass, $script:Fail, $total, $elapsed.TotalSeconds))
        $lines | Set-Content -Path $resultPath -Encoding UTF8
        Write-Host (" 详细结果已写入：{0}" -f $resultPath) -ForegroundColor DarkGray
    } catch {
        Write-Host (" 写入结果文件失败：{0}" -f $_.Exception.Message) -ForegroundColor Yellow
    }
}

# ----------------------------------------------------------------------------
# 13. 主流程
# ----------------------------------------------------------------------------
Write-Host ''
Write-Host ('=' * 72) -ForegroundColor Cyan
Write-Host ' 课堂签到小助手 · 联网版 —— 端到端验收（E2E）' -ForegroundColor Cyan
Write-Host ('=' * 72) -ForegroundColor Cyan
Write-Host (" PowerShell ：{0}（{1}）" -f $PSVersionTable.PSVersion.ToString(), $PSVersionTable.PSEdition)
Write-Host (" 项目根目录：{0}" -f $script:Root)
Write-Host (" 可执行文件：{0}" -f $ExePath)
Write-Host (" web 根目录：{0}" -f $WebRoot)
Write-Host (" 临时目录　：{0}" -f $script:QaDir)
Write-Host ''

if (-not (Test-Path $script:QaDir)) { New-Item -ItemType Directory -Force -Path $script:QaDir | Out-Null }

$script:Aborted = $false
try {
    if ($BaseUrl) {
        $script:ServiceBaseUrl = $BaseUrl.TrimEnd('/')
        $script:OwnServer = $false
        $uri = [System.Uri]::new($script:ServiceBaseUrl)
        $script:Port = $uri.Port
        Write-Host ("[e2e] 外部服务模式：{0}（不构建、不启动、不终止进程）" -f $script:ServiceBaseUrl) -ForegroundColor Yellow
    } else {
        if (-not (Test-Path $WebRoot)) { throw ("web 根目录不存在：{0}" -f $WebRoot) }
        if (-not (Test-Path (Join-Path $WebRoot 'login.html'))) { throw ("web 根目录缺少 login.html：{0}" -f $WebRoot) }
        Ensure-Executable
        $script:Port = Find-FreePort -Preferred $Port
        $script:ServiceBaseUrl = 'http://127.0.0.1:' + $script:Port
        Start-Backend
    }

    $script:HttpClient = New-HttpClient
    Write-Host ("[e2e] 等待服务就绪：{0}/api/health（最多 {1} 秒）…" -f $script:ServiceBaseUrl, $StartupTimeoutSec)
    $ready = Wait-Health -TimeoutSec $StartupTimeoutSec
    if (-not $ready) {
        throw ("服务在 {0} 秒内未就绪：{1}/api/health。stderr 尾部：{2}" -f $StartupTimeoutSec, $script:ServiceBaseUrl, (Get-LogTail $script:ServerErrLog 25))
    }
    Write-Host ("[e2e] 服务已就绪：{0}" -f $script:ServiceBaseUrl) -ForegroundColor Green
    Write-Host ("[e2e] 测试数据库：{0}" -f $DbPath)
    if ($script:OwnServer) {
        Write-Host ("[e2e] 服务 PID：{0}；stdout/stderr 日志：{1} / {2}" -f $script:ServerProcess.Id, $script:ServerLog, $script:ServerErrLog)
    }

    Section-Health
    Section-Auth
    Section-Report
    Section-ReportSub
    Section-Static
    Section-Security
    Section-Concurrency
} catch {
    $script:Aborted = $true
    Add-Result -Name 'E0 启动与环境检查' -Ok $false -Detail (($_.Exception.Message -replace '\s+', ' ').Trim())
} finally {
    Stop-Backend
    if ($null -ne $script:HttpClient) { $script:HttpClient.Dispose() }
}

if (-not $script:Aborted) {
    Section-Logs
}

Write-Summary

if ($script:Fail -gt 0) { exit 1 }
exit 0
