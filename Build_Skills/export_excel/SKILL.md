# export_excel · 汇总导出 Excel

## 用途

把签到汇总数据整理成 `.xlsx`，作为可存档、可复用的数据源反馈给用户。
多次统计可以合并进同一个工作簿（每次统计一个 Sheet）。

## 用法

```bash
python scripts/csv_to_xlsx.py <输入汇总csv> <输出xlsx>
```

- 输入：页面"导出汇总 CSV"按钮产出的 CSV（UTF-8 带 BOM，场次表 + 学生表两段式）
- 输出：格式化 `.xlsx`（表头加粗、状态列着色、列宽自适应）

## 多 Sheet 合并

重复运行时传入 `--sheet "第3周"` 可指定 Sheet 名，同一输出文件会追加而非覆盖。

## 依赖

仅依赖 `openpyxl`，离线可用。
