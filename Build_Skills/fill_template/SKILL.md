# fill_template · 填充模板 SOP

本文件是把用户数据灌入模板的**标准作业流程**。按顺序执行，不要跳步。

## 模板结构速查

| 位置 | 内容 | 什么时候动它 |
| --- | --- | --- |
| `src/js/data.js` | 名单 `ROSTER_NAMES`、最新场次 `LATEST_SESSION`、座位 `LATEST_SEATS`、请假名单 `LEAVE_NAMES`、历史演示数据生成器 | **每次填数据只改这里** |
| `src/js/app.js` | 渲染与交互逻辑 | 不改，除非用户要求新功能 |
| `src/js/charts.js` | Canvas 图表库 | 不改 |
| `src/css/style.css` | 校园主题样式 | 不改，除非用户要求换主题 |
| `index.html` | 页面骨架 | 不改，除非增删面板 |
| `assets/` | 校园照片 | 用户提供新照片时替换 |

## SOP（5 步）

### 1. 校验

先按 `collect_data` 的校验清单过一遍用户数据，不过就回去问。

### 2. 替换名单

`src/js/data.js` → `ROSTER_NAMES` 数组。注意保持 UTF-8 编码。

### 3. 填最新场次

- `LATEST_SESSION`：日期、课程、应到/实到/迟到/早退/缺勤/请假，`rate` 用 `实到/应到*100` 保留一位小数。
- 有座位接龙 → 填 `LATEST_SEATS`（解析规则见文件头注释：列 0-3 = 左/中左/中右/右，倒数第 N 排 = 总排数 +1 -N，歧义位置加 `note` 字段标记并告知用户）。
- 有请假 → 填 `LEAVE_NAMES`。

### 4. 自检（打开页面前）

- [ ] 每个学生 `checkins ≤ totalSessions`
- [ ] `streak ≤ checkins`
- [ ] `present + late + early + absent + leave = total`
- [ ] 座位图人数 = 实到人数
- [ ] 页面无网络环境下双击可打开、无 console 报错

### 5. 交付

告知用户改了哪几个数组、有没有歧义位置被标记了 `note`。

## 快通道：有 CSV 时

如果用户的数据已经是表格，走 `excel_interface` 技能：一条命令把 CSV 转成 `src/js/custom_data.js`，页面自动加载，连 `data.js` 都不用改。
`src/js/custom_data.js` 默认有一个空占位文件（避免页面 404）；生成真实数据后不要提交到公开仓库，要回退演示数据就清空它。
