# ============================================================
# wps-form.ps1 · 一键准备 WPS 签到表单
#
#   WPS 表单没有开放接口，「创建表单」只能在网页上点。
#   这个脚本把能自动的都做了：
#     1. 生成题目清单（题干/题型/选项/必填/提示语）
#     2. 复制到剪贴板，建表时直接粘
#     3. 打开 WPS 表单创建页
#     4. 可选：生成一份 CSV 模板，用来先试导入
#
#   用法：
#     powershell -ExecutionPolicy Bypass -File scripts\wps-form.ps1
#     ... -PrintOnly          只打印，不开浏览器
#     ... -ExportTemplate     额外写一份 docs\wps-form-template.csv
#     ... -NoClipboard        不碰剪贴板
# ============================================================
param(
    [switch]$PrintOnly,
    [switch]$ExportTemplate,
    [switch]$NoClipboard,
    [string]$CsvPath = ''
)
$ErrorActionPreference = 'Stop'
try { chcp 65001 | Out-Null; [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$template = Join-Path $root 'docs\wps-form-template.csv'

$lines = @(
    '【WPS 签到表单 · 题目清单】',
    '',
    '表单设置：',
    '  · 每人限填一次',
    '  · 截止时间：当天上课后 10 分钟',
    '  · 关闭「收集微信昵称」、关闭匿名提交',
    '',
    '题目：',
    '  1. 学号      单行文本  必填  （提示：例如 2024010101）',
    '  2. 姓名      单行文本  必填  （提示：与班级名单一致）',
    '  3. 今日状态  单选题    必填  选项：已到 / 迟到 / 早退 / 请假 / 缺勤',
    '  4. 请假原因  多行文本  选填  （提示：仅请假时填写）',
    '  5. 备注      多行文本  选填',
    '',
    '填完导出：后台「数据」→ 导出 Excel → 另存为 CSV（UTF-8）',
    '入库命令：powershell -File scripts\wps-sync.ps1 -Csv 导出的.csv'
)

foreach ($line in $lines) { Write-Host $line }

if (-not $NoClipboard) {
    try {
        Set-Clipboard -Value ($lines -join [Environment]::NewLine)
        Write-Host ''
        Write-Host '✅ 题目清单已复制到剪贴板' -ForegroundColor Green
    } catch {
        Write-Host ('（复制剪贴板失败：' + $_.Exception.Message + '）') -ForegroundColor Yellow
    }
}

if ($ExportTemplate) {
    $target = if ($CsvPath) { $CsvPath } else { $template }
    if (Test-Path $template) {
        Copy-Item $template $target -Force
        Write-Host ('✅ CSV 模板已写入：' + $target) -ForegroundColor Green
    } else {
        Write-Host '找不到 docs\wps-form-template.csv' -ForegroundColor Yellow
    }
}

if (-not $PrintOnly) {
    $url = 'https://f.wps.cn/form/'
    try {
        Start-Process $url
        Write-Host ''
        Write-Host ('已打开：' + $url + '  → 新建表单 → 照清单粘贴即可') -ForegroundColor Cyan
    } catch {
        Write-Host ('请手动打开：' + $url) -ForegroundColor Yellow
    }
}
