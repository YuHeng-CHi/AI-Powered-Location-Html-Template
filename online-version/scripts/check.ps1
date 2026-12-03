# ============================================================
# scripts/check.ps1 · 一键自检
# ------------------------------------------------------------
# 顺序：停止旧进程 → 构建 → 前端语法 → 冒烟 → 审核模式
# 任一步失败立即停止，并给出退出码。日常改完代码跑一次即可。
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File scripts/check.ps1
#   powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -SkipBuild
# ============================================================
param(
    [switch]$SkipBuild,
    [switch]$SkipUI,
    [int]$SmokePort = 8620,
    [int]$ReviewPort = 8621
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

function Step([string]$name) {
    Write-Host ""
    Write-Host ("===== " + $name + " =====") -ForegroundColor Cyan
}

# 记录审核站初始状态：自检结束时恢复，避免自检把正式站点停掉
$reviewWasRunning = [bool](Get-NetTCPConnection -LocalPort 80 -State Listen -ErrorAction SilentlyContinue)
$reviewVbs = Join-Path ([Environment]::GetFolderPath('Startup')) 'ZaiXueXiDeYu-ReviewSite.vbs'

$failed = $false
try {
Step "1/6 停止旧进程"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "stop-all.ps1") | Out-Null
Start-Sleep -Seconds 2

if (-not $SkipBuild) {
    Step "2/6 构建后端"
    if (Test-Path "build\attendance_server.exe") {
        Remove-Item "build\attendance_server.exe" -Force -ErrorAction SilentlyContinue
    }
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "..\build.ps1")
    if ($LASTEXITCODE -ne 0) { throw "构建失败（exit $LASTEXITCODE）" }
} else {
    Step "2/6 构建（已跳过）"
}

Step "3/6 语法检查（前端 JS + PowerShell 脚本）"
$jsFiles = Get-ChildItem "web/src/js" -Recurse -Filter "*.js" | Sort-Object FullName
$bad = 0
foreach ($file in $jsFiles) {
    & node --check $file.FullName 2>$null
    if ($LASTEXITCODE -ne 0) {
        Write-Host ("  [FAIL] " + $file.Name) -ForegroundColor Red
        $bad++
    }
}
Write-Host ("  检查 {0} 个 JS 文件，失败 {1} 个" -f $jsFiles.Count, $bad)
if ($bad -gt 0) { throw "前端语法检查失败" }

# PowerShell 脚本语法（历史教训：少一个右括号会静默坏掉）
$psFiles = Get-ChildItem "scripts","tests" -Recurse -Filter "*.ps1" | Sort-Object FullName
$psBad = 0
foreach ($file in $psFiles) {
    $parseErrors = $null
    [void][System.Management.Automation.Language.Parser]::ParseFile($file.FullName, [ref]$null, [ref]$parseErrors)
    if ($parseErrors -and $parseErrors.Count -gt 0) {
        Write-Host ("  [FAIL] " + $file.Name + ": " + $parseErrors[0].Message) -ForegroundColor Red
        $psBad++
    }
}
Write-Host ("  检查 {0} 个 PS1 脚本，失败 {1} 个" -f $psFiles.Count, $psBad)
if ($psBad -gt 0) { throw "PowerShell 语法检查失败" }

Step "4/6 冒烟测试"
& powershell -NoProfile -ExecutionPolicy Bypass -File "tests\release-smoke.ps1" -Port $SmokePort
if ($LASTEXITCODE -ne 0) { throw "冒烟测试失败（exit $LASTEXITCODE）" }

Step "5/6 审核模式测试"
& powershell -NoProfile -ExecutionPolicy Bypass -File "tests\review-mode-check.ps1" -Port $ReviewPort
if ($LASTEXITCODE -ne 0) { throw "审核模式测试失败（exit $LASTEXITCODE）" }

if (-not $SkipUI) {
    Step "6/6 前端 UI 回归（浏览器真跑）"
    & powershell -NoProfile -ExecutionPolicy Bypass -File "tests\ui-regression.ps1" -Port ($SmokePort + 100) -CdpPort ($SmokePort + 200)
    if ($LASTEXITCODE -ne 0) { throw "UI 回归失败（exit $LASTEXITCODE）" }
} else {
    Step "6/6 前端 UI 回归（已跳过）"
}

Write-Host ""
    Write-Host ""
    Write-Host "全部通过：构建 + 前端语法 + 冒烟 + 审核模式 + UI 回归" -ForegroundColor Green
} catch {
    Write-Host ""
    Write-Host ("自检失败：" + $_.Exception.Message) -ForegroundColor Red
    $failed = $true
} finally {
    # 无论成功失败都恢复审核站（自检会停掉所有服务，不能把站点留在关闭状态）
    if ($reviewWasRunning -and (Test-Path $reviewVbs)) {
        if (-not (Get-NetTCPConnection -LocalPort 80 -State Listen -ErrorAction SilentlyContinue)) {
            Start-Process -FilePath 'wscript.exe' -ArgumentList ('"' + $reviewVbs + '"') -WindowStyle Hidden
            Start-Sleep -Seconds 6
            Write-Host ("恢复审核站: " + [bool](Get-NetTCPConnection -LocalPort 80 -State Listen -ErrorAction SilentlyContinue)) -ForegroundColor DarkGray
        }
    }
}

if ($failed) { exit 1 }
exit 0
