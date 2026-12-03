# ============================================================
# scripts/check-encoding.ps1 · 检查脚本文件的编码/BOM
#
# 为什么需要：Windows PowerShell 5.1 读 .ps1 时，没有 BOM 就按系统 ANSI（GBK）
# 解码中文，于是注释和字符串里的中文乱码，严重时整个脚本语法错误
# （「Array index expression is missing or not valid」就是这么来的）。
# 编辑器（尤其自动重写文件的工具）很容易把 BOM 弄丢，所以提交前跑一下。
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File scripts\check-encoding.ps1
#   ... -Fix      # 直接补上 BOM
# 退出码：0 = 全部正常；1 = 有文件需要处理。
# ============================================================
param([switch]$Fix)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root

$utf8Strict = New-Object System.Text.UTF8Encoding($false, $true)
$bad = 0
$files = Get-ChildItem -Recurse -File -Include *.ps1, *.bat, *.cmd |
    Where-Object { $_.FullName -notlike '*\build*' -and $_.FullName -notlike '*\tests\tmp*' -and $_.FullName -notlike '*\.git*' }

foreach ($file in $files) {
    $bytes = [System.IO.File]::ReadAllBytes($file.FullName)
    if ($bytes.Length -eq 0) { continue }
    $hasBom = ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF)

    $text = $null
    try {
        $text = $utf8Strict.GetString($bytes)
        if ($hasBom) { $text = $text.Substring(1) }
    } catch {
        "[非 UTF-8] " + $file.FullName
        $bad++
        continue
    }

    # 只有含非 ASCII 字符的脚本才必须带 BOM
    $hasWide = $false
    foreach ($ch in $text.ToCharArray()) {
        if ([int][char]$ch -gt 127) { $hasWide = $true; break }
    }
    if (-not $hasWide -or $hasBom) { continue }

    if ($Fix) {
        $payload = ([System.Text.Encoding]::UTF8.GetBytes($text))
        $withBom = New-Object byte[] ($payload.Length + 3)
        $withBom[0] = 0xEF; $withBom[1] = 0xBB; $withBom[2] = 0xBF
        [Array]::Copy($payload, 0, $withBom, 3, $payload.Length)
        [System.IO.File]::WriteAllBytes($file.FullName, $withBom)
        "[已补 BOM] " + $file.FullName
    } else {
        "[缺 BOM] " + $file.FullName + "（PowerShell 5.1 会按 GBK 解码，中文会乱码/报错）"
        $bad++
    }
}

if ($bad -gt 0) {
    "共 $bad 个文件需要处理；加 -Fix 可直接补 BOM。"
    exit 1
}
"编码检查通过：$($files.Count) 个脚本文件（.ps1/.bat）都带 BOM 或纯 ASCII。"
exit 0
