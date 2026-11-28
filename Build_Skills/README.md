# Build_Skills

Build-AI 与用户交互、补全本模板所使用的技能集。每个技能是一个独立目录，内含 `SKILL.md`。
本目录是**给 AI 看的操作手册**，网页模板本身（`index.html` + `src/`）不依赖它运行。

## 技能清单

| 技能 | 职责 | 触发时机 |
| --- | --- | --- |
| `collect_data` | 向用户索要签到数据；不确定含义时必须提问；按清单校验合理性 | 用户只说"帮我做个签到统计"但没给数据，或数据有歧义 |
| `fill_template` | 填模板 SOP：改哪个文件哪个数组，每步怎么自检 | 数据齐全且校验通过后 |
| `excel_interface` | CSV → `src/js/custom_data.js` 一键转换（含校验），页面自动加载 | 用户数据在 Excel/表格里 |
| `export_excel` | 把签到汇总整理成 `.xlsx` 反馈给用户 | 用户要求存档 / 多次统计合并 |
| `roast_user` | 当用户的想法不切实际时，狠狠骂回去 | 用户许愿时 |

## 数据契约（模板的数据接口）

模板渲染依赖一个对象，结构如下，Build-AI 填模板时必须产出同样的结构：

```js
{
  meta: { className, teacher, period, totalSessions, totalStudents, generatedAt },
  sessions: [{ date, course, total, present, late, early, absent, leave, rate,
               weekday?, avgTime? }], // weekday/avgTime 可选；页面暂不消费，CSV 通道不生成
  students: [{ id, name, checkins, late, rate, streak, status, onLeave }], // status: ok|warn|bad
  latest: { // 可选，有接龙位置数据时提供
    session, timeLabel, rows, cols,
    seats: [{ name, col, row, note? }],
    leaveNames: []
  }
}
```

两条填数据通道：

- **手工通道**：按 `fill_template` 的 SOP 直接改 `src/js/data.js`。
- **快通道**：`excel_interface` 一条命令生成 `src/js/custom_data.js`，页面自动优先加载；清空该文件（保留占位注释）即恢复演示数据。
  `custom_data.js` 默认有一个空占位文件（避免页面 404），真实数据写入后**不要提交到公开仓库**。

字段含义不确定时**必须问用户**（见 `collect_data`），不允许编造真实学生的数据（演示种子数据除外）。
