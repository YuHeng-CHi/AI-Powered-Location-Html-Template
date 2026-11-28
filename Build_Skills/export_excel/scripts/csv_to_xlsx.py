#!/usr/bin/env python3
"""csv_to_xlsx.py · 把页面导出的签到汇总 CSV 转成格式化 Excel。

用法（需要 Python 3 + openpyxl）：
    python csv_to_xlsx.py <输入csv> <输出xlsx> [--sheet 工作表名]
    python csv_to_xlsx.py <输入csv> <输出xlsx> [--sheet=工作表名]

--sheet 指定 Sheet 名；同一输出文件重复运行会追加新 Sheet 而不是覆盖。

输入格式（页面"导出汇总 CSV"产出）：
    第一段：日期,课程,应到,实到,迟到,早退,缺勤,出勤率%
    空行分隔
    第二段：学号,姓名,签到次数,迟到次数,出勤率%,最长连续,状态
"""

import csv
import sys
import io

from openpyxl import Workbook, load_workbook
from openpyxl.styles import Font, PatternFill, Alignment
from openpyxl.utils import get_column_letter

HEADER_FILL = PatternFill("solid", fgColor="1A2540")
HEADER_FONT = Font(bold=True, color="22D3EE")
STATUS_COLORS = {"ok": "34D399", "warn": "FBBF24", "bad": "F87171"}


def read_sections(path):
    with io.open(path, encoding="utf-8-sig") as f:
        rows = [row for row in csv.reader(f) if any(c.strip() for c in row)]
    sections, cur = [], []
    for row in rows:
        if row[0] in ("日期", "学号"):
            if cur:
                sections.append(cur)
            cur = [row]
        else:
            cur.append(row)
    if cur:
        sections.append(cur)
    return sections


def write_section(ws, rows, start_row):
    header = rows[0]
    for j, h in enumerate(header, 1):
        c = ws.cell(start_row, j, h)
        c.fill = HEADER_FILL
        c.font = HEADER_FONT
        c.alignment = Alignment(horizontal="center")
    for i, row in enumerate(rows[1:], start_row + 1):
        for j, v in enumerate(row, 1):
            try:
                v = float(v) if "." in v else int(v)
            except (ValueError, TypeError):
                pass
            cell = ws.cell(i, j, v)
            # 状态列着色
            if isinstance(v, str) and v.lower() in STATUS_COLORS:
                cell.font = Font(bold=True, color=STATUS_COLORS[v.lower()])
    return start_row + len(rows)


def autofit(ws):
    for col in ws.columns:
        width = max(len(str(c.value or "")) * (1.9 if any(ord(ch) > 127 for ch in str(c.value or "")) else 1.1) for c in col) + 3
        ws.column_dimensions[get_column_letter(col[0].column)].width = min(width, 30)


def parse_args(argv):
    """解析参数：同时支持 --sheet=名字 与 --sheet 名字 两种写法。"""
    positional, sheet_name = [], None
    i = 0
    while i < len(argv):
        a = argv[i]
        if a.startswith("--sheet="):
            sheet_name = a.split("=", 1)[1]
        elif a == "--sheet":
            i += 1
            if i >= len(argv):
                print("错误：--sheet 后面需要跟工作表名，例如 --sheet 第3周")
                sys.exit(1)
            sheet_name = argv[i]
        elif a.startswith("--"):
            print(f"警告：忽略未知参数 {a}")
        else:
            positional.append(a)
        i += 1
    return positional, sheet_name


def main():
    args, sheet_name = parse_args(sys.argv[1:])
    if len(args) < 2:
        print(__doc__)
        sys.exit(1)
    src, dst = args[0], args[1]
    if not sheet_name:
        sheet_name = "签到汇总"

    sections = read_sections(src)
    try:
        wb = load_workbook(dst)
        if sheet_name in wb.sheetnames:
            del wb[sheet_name]
    except FileNotFoundError:
        wb = Workbook()
        wb.remove(wb.active)
    ws = wb.create_sheet(sheet_name)

    row = 1
    for sec in sections:
        row = write_section(ws, sec, row)
        row += 2
    autofit(ws)
    wb.save(dst)
    print(f"OK · {len(sections)} 个数据段 → {dst} [{sheet_name}]")


if __name__ == "__main__":
    main()
