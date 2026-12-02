# ============================================================
# wps-sync.ps1 · 把 WPS 表单导出的 CSV 自动灌进系统
#
#   典型用法（放后台常驻，导出即入库）：
#     powershell -ExecutionPolicy Bypass -File scripts\wps-sync.ps1 -Watch
#
#   用到的接口：POST /api/integrations/wps/import（kind=checkins）
#   幂等键 wps-<场次日期>-<学号>，所以重复同步是安全的。
#
#   参数：
#     -Csv <path|dir>    CSV 文件或目录（目录取最新的 .csv；默认 Downloads）
#     -SessionId <id>    指定场次；不填则按 CSV 里的日期自动匹配当天场次
#     -Port 8080         服务端口
#     -AdminPassword     管理员密码（默认读 data/config.json 提示）
#     -Watch             每 -Interval 秒检查一次，文件有更新就同步
#     -Force             补录历史场次（忽略签到时间窗）
#     -DryRun            只解析不写库
# ============================================================
param(
    [string]$Csv = '',
    [int]$SessionId = 0,
    [int]$Port = 8080,
    [string]$AdminPassword = 'Cmhmc233.',
    [int]$Interval = 15,
    [switch]$Watch,
    [switch]$Force,
    [switch]$DryRun
)
$ErrorActionPreference = 'Stop'
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

function Expand-ApiEnvelope($obj) {
    # 协议 v2：{ ok, data } → 平铺，兼容脚本里直接读字段
    if ($null -eq $obj) { return $obj }
    $names = $obj.PSObject.Properties.Name
    if (($names -contains 'ok') -and ($names -contains 'data') -and ($obj.data -is [pscustomobject])) {
        $merged = @{}
        $obj.data.PSObject.Properties | ForEach-Object { $merged[$_.Name] = $_.Value }
        $merged['ok'] = $obj.ok
        return [pscustomobject]$merged
    }
    return $obj
}

$base = 'http://127.0.0.1:' + $Port

function Login {
    $body = @{ username = 'admin'; password = $AdminPassword } | ConvertTo-Json
    $login = Expand-ApiEnvelope (Invoke-RestMethod ($base + '/api/auth/login') -Method Post -ContentType 'application/json; charset=utf-8' -Body $body)
    return $login.token
}

function Resolve-CsvPath([string]$path) {
    if (-not $path) { $path = Join-Path $env:USERPROFILE 'Downloads' }
    if (Test-Path $path -PathType Container) {
        $latest = Get-ChildItem $path -Filter '*.csv' -File -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if (-not $latest) { throw ('目录里没有 CSV：' + $path) }
        return $latest.FullName
    }
    if (-not (Test-Path $path)) { throw ('找不到 CSV：' + $path) }
    return (Resolve-Path $path).Path
}

function SyncOnce([string]$csvPath, $headers) {
    $info = Get-Item $csvPath
    Write-Host ('→ 读取 ' + $csvPath + '  (' + [math]::Round($info.Length / 1KB, 1) + ' KB, ' + $info.LastWriteTime.ToString('HH:mm:ss') + ')') -ForegroundColor Cyan

    # 必须强转 [string]：Get-Content -Raw 的返回值带 ETS 包装，
    # 直接塞进 ConvertTo-Json 会变成 {"value": "..."}，服务端解析不到 csv
    $raw = [string](Get-Content $csvPath -Raw -Encoding UTF8)
    if (-not $raw.Trim()) { Write-Host '  文件是空的，跳过' -ForegroundColor Yellow; return }

    # 从 CSV 里猜日期（表头后的第一行，形如 2026-12-02 ...）
    $dateHint = ''
    $firstData = ($raw -split "`n") | Where-Object { $_.Trim() } | Select-Object -Skip 1 -First 1
    if ($firstData -match '(\d{4}-\d{2}-\d{2})') { $dateHint = $matches[1] }

    $sessionArg = if ($SessionId -gt 0) { @{ sessionId = $SessionId } }
                   elseif ($dateHint) { @{ date = $dateHint } }
                   else { @{ date = (Get-Date).ToString('yyyy-MM-dd') } }

    $payload = @{ kind = 'checkins'; csv = $raw } + $sessionArg
    if ($Force) { $payload['force'] = $true }

    if ($DryRun) {
        Write-Host ('  [演练] 将导入到 ' + (($sessionArg.GetEnumerator() | ForEach-Object { $_.Key + '=' + $_.Value }) -join ' ')) -ForegroundColor DarkGray
        return
    }

    try {
        $result = Expand-ApiEnvelope (Invoke-RestMethod ($base + '/api/integrations/wps/import') -Method Post `
            -ContentType 'application/json; charset=utf-8' -Headers $headers -Body ($payload | ConvertTo-Json -Depth 5))
    } catch {
        $msg = $_.Exception.Message
        try { $sr = New-Object System.IO.StreamReader($_.Exception.Response.GetResponseStream()); $msg = $sr.ReadToEnd() } catch { }
        Write-Host ('  ✗ 导入失败：' + $msg) -ForegroundColor Red
        return
    }

    Write-Host ('  场次 #' + $result.sessionId + ' ' + $result.date + ' ' + $result.course) -ForegroundColor DarkGray
    Write-Host ('  总 ' + $result.total + ' 行 → 已记录 ' + $result.accepted + '，重复 ' + $result.duplicates + '，未通过 ' + $result.rejected) -ForegroundColor Green
    foreach ($row in $result.details) {
        if ($row.outcome -ne 'accepted') {
            Write-Host ('    · ' + $row.studentNo + ' ' + $row.name + '：' + $row.message) -ForegroundColor Yellow
        }
    }
}

Write-Host '== WPS 表单同步 ==' -ForegroundColor Cyan
$headers = @{ Authorization = 'Bearer ' + (Login) }

if (-not $Watch) {
    SyncOnce (Resolve-CsvPath $Csv) $headers
    exit 0
}

$lastStamp = ''
Write-Host ('开始监听（每 ' + $Interval + ' 秒检查一次，Ctrl+C 停止）') -ForegroundColor Cyan
while ($true) {
    try {
        $path = Resolve-CsvPath $Csv
        $item = Get-Item $path
        $stamp = $item.LastWriteTimeUtc.Ticks.ToString() + '-' + $item.Length
        if ($stamp -ne $lastStamp) {
            $lastStamp = $stamp
            SyncOnce $path $headers
        }
    } catch {
        Write-Host ('  等待文件：' + $_.Exception.Message) -ForegroundColor DarkGray
    }
    Start-Sleep -Seconds $Interval
}
