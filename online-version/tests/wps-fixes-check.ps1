# ============================================================
# wps-fixes-check.ps1 · WPS 归档 / 答卷改人 / 限流回归
#
#   覆盖三条关键路径（对应 2026-12-03 复核发现的问题）：
#     1. 归档被拒绝（目标场次已删除）时记录仍留在暂存池，并回传原因；
#     2. 已归档答卷换成另一名学生后，旧学生的考勤被撤销且留痕；
#     3. 直连客户端伪造 X-Forwarded-For 换不到新的限流身份。
#
#   用法： powershell -ExecutionPolicy Bypass -File tests\wps-fixes-check.ps1
#          ... -SkipRateLimit     （只跑业务路径，不占用局域网端口）
#          ... -LanIp 192.168.1.10（多网卡时手动指定，用于“直连”验证）
#
#   前提： 已用 build.ps1 构建；本机有 python（3.8+，只用标准库）。
# ============================================================
param(
    [string]$QtDir = $env:CMAKE_PREFIX_PATH,
    [int]$Port = 18100,
    [string]$Db = '',
    [string]$LanIp = '',
    [string]$Exe = '',
    [switch]$SkipRateLimit
)
$ErrorActionPreference = 'Stop'
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$root = Split-Path $PSScriptRoot -Parent
if ($Exe) { $exe = $Exe } else { $exe = Join-Path $root 'build\attendance_server.exe' }
if (-not [System.IO.Path]::IsPathRooted($exe)) { $exe = Join-Path $root $exe }
if (-not (Test-Path $exe)) { throw ('未找到可执行文件，请先运行 build.ps1：' + $exe) }
if (-not (Get-Command python -ErrorAction SilentlyContinue)) { throw '需要 python（3.8+）。' }

# Qt 运行库：exe 不打包 DLL，需要把 Qt/bin 放进 PATH
if (-not $QtDir) {
    $candidates = @('D:\AAA_Software\Qt6\6.12.0\msvc2022_64', 'D:\AAA_Software\Qt\6.12.0\msvc2022_64')
    foreach ($base in @('D:\AAA_Software', 'C:\Qt')) {
        Get-ChildItem $base -Directory -Filter 'Qt*' -ErrorAction SilentlyContinue | ForEach-Object {
            Get-ChildItem $_.FullName -Directory -ErrorAction SilentlyContinue | ForEach-Object {
                Get-ChildItem $_.FullName -Directory -Filter 'msvc*' -ErrorAction SilentlyContinue | ForEach-Object {
                    $candidates += $_.FullName
                }
            }
        }
    }
    $QtDir = $candidates | Where-Object { Test-Path (Join-Path $_ 'bin\Qt6Core.dll') } | Select-Object -First 1
}
if (-not $QtDir) { throw '找不到 Qt6 运行库目录，请用 -QtDir 指定。' }
$env:PATH = (Join-Path $QtDir 'bin') + ';' + $env:PATH

if (-not $Db) { $Db = Join-Path $root 'tests\tmp\wps-fixes.db' }
$Db = [System.IO.Path]::GetFullPath($Db)
New-Item -ItemType Directory -Force -Path (Split-Path $Db -Parent) | Out-Null
foreach ($p in @($Db, "$Db-wal", "$Db-shm", "$Db-journal")) {
    if (Test-Path $p) { Remove-Item -Force $p }   # 只删本次要用的临时库
}

if (-not $LanIp -and -not $SkipRateLimit) {
    $LanIp = (Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue |
              Where-Object { $_.IPAddress -notlike '127.*' -and $_.IPAddress -notlike '169.254.*' } |
              Select-Object -First 1 -ExpandProperty IPAddress)
}

$stdout = Join-Path $root 'tests\tmp\wps-fixes-server.out.txt'
$stderr = Join-Path $root 'tests\tmp\wps-fixes-server.err.txt'
$proc = Start-Process -FilePath $exe -WindowStyle Hidden -PassThru -ArgumentList @(
    '--headless', '--host', '0.0.0.0', '--port', "$Port", '--db', $Db,
    '--web-root', (Join-Path $root 'web'), '--site-mode', 'app'
) -RedirectStandardOutput $stdout -RedirectStandardError $stderr

$base = "http://127.0.0.1:$Port"
$script:failCode = 1
try {
    $ready = $false
    for ($i = 0; $i -lt 40; $i++) {
        if ($proc.HasExited) { break }
        try {
            $resp = Invoke-WebRequest -UseBasicParsing -Uri "$base/api/health" -TimeoutSec 2
            if ($resp.StatusCode -eq 200) { $ready = $true; break }
        } catch { Start-Sleep -Milliseconds 500 }
    }
    if (-not $ready) {
        $err = if (Test-Path $stderr) { Get-Content $stderr -Tail 20 } else { @() }
        throw ("服务未能在端口 $Port 就绪：" + ($err -join ' / '))
    }

    $argList = @((Join-Path $PSScriptRoot 'verify-wps-fixes.py'), '--base', $base, '--db', $Db)
    if ($LanIp -and -not $SkipRateLimit) { $argList += @('--lan-ip', $LanIp) }
    python @argList
    $script:failCode = $LASTEXITCODE
} finally {
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
}
exit $script:failCode