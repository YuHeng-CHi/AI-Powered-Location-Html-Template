# ============================================================
# wps-form.ps1 · 一键准备 WPS 签到表单
#
#   WPS 表单没有开放接口，「创建表单」只能在网页上点。
#   这个脚本把能自动的都做了：
#     1. 打印题目清单与表单设置（v2 设计稿）
#     2. 复制到剪贴板，建表时直接粘
#     3. 打开 WPS 表单创建页
#     4. 可选：生成一份 CSV 模板，用来先试导入
#
#   用法：
#     powershell -ExecutionPolicy Bypass -File scripts\wps-form.ps1
#     ... -PrintOnly          只打印，不开浏览器
#     ... -ExportTemplate     额外写一份 CSV 模板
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

$root = Split-Path $PSScriptRoot -Parent
$template = Join-Path $root 'docs\wps-form-template.csv'

$lines = @(
    '【WPS 课堂签到表单 · 一键照抄】',
    '',
    '表单名称：课堂签到 · <课程> · <班级>',
    '',
    '== 表单设置 ==',
    '  每人限填一次      : 开',
    '  截止时间          : 当堂课后 15 分钟',
    '  收集微信昵称      : 关',
    '  匿名提交          : 关',
    '  提交后提示        : 已提交，考勤以老师后台为准',
    '',
    '== 题目（5 题）==',
    '  1. 学号        单行文本  必填  数字 10 位   提示：例如 2024010101',
    '  2. 姓名        单行文本  必填  2~4 字      提示：与班级名单一致，用来核对学号',
    '  3. 本次考勤    单选题    必填  已到 / 迟到 / 请假',
    '                             提示：正常到教室选已到，晚到选迟到',
    '  4. 请假事由    多行文本  选填  200 字      提示：选请假的必填，其他人留空',
    '  5. 备注        多行文本  选填  200 字      提示：选填',
    '',
    '== 表单说明（粘到顶部）==',
    '  填表说明：',
    '  1. 学号按 10 位完整填写，姓名与班级名单保持一致。',
    '  2. 正常到教室选「已到」；晚到选「迟到」；不能来选「请假」并写明事由。',
    '  3. 每人只能提交一次，提交前请核对学号。填错了找老师改，不要重新开表。',
    '  4. 「缺勤」不需要选——没提交的人，系统会自动记为缺勤。',
    '',
    '== 建好后 ==',
    '  导出：后台「数据」→ 导出 Excel → 另存为 CSV（UTF-8）',
    '  入库：powershell -File scripts\wps-sync.ps1 -Csv 导出的.csv',
    '  推送（推荐）：表单设置 → 数据推送 → 粘回调地址'
)

foreach ($line in $lines) { Write-Host $line }

if (-not $NoClipboard) {
    try {
        Set-Clipboard -Value ($lines -join [Environment]::NewLine)
        Write-Host ''
        Write-Host '✅ 清单已复制到剪贴板' -ForegroundColor Green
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
