# fill_template · 填充模板 SOP

本文件是把用户数据灌入模板的**标准作业流程**。按顺序执行，不要跳步。

> 本 release 是**空模板**：`src/js/data.js` 不内置任何名单与场次，只负责返回空数据集。
> 填数据有两条通道，**优先快通道**（不用改任何源文件）。

## 通道 A（快通道，推荐）：有表格数据时

走 `excel_interface` 技能：一条命令把两段式 CSV 转成 `src/js/custom_data.js`，页面自动加载，零手工改码。

```bash
node Build_Skills/excel_interface/scripts/csv_to_datajs.mjs <输入.csv> --class "班级名" --teacher "教师名"
```

## 通道 B（手工通道）：数据零散、或带座位接龙时

直接在 `src/js/custom_data.js` 里手写数据对象（页面优先加载它，覆盖空数据集）。**不要**去改 `src/js/data.js` 或 `src/js/app.js`。

### 1. 校验

先按 `collect_data` 的校验清单过一遍用户数据，不过就回去问。

### 2. 写 `src/js/custom_data.js`

最小骨架（UTF-8 编码，注意结尾分号）：

```js
const CUSTOM_DATA = {
  meta: {
    className: "早八线代班",
    teacher: "王老师",
    period: "11/24 ~ 11/27",   // 首场日期 ~ 末场日期
    totalSessions: 2,
    totalStudents: 3,
    generatedAt: "2026-11-27",
  },
  sessions: [
    // 每场一行；rate = 实到/应到*100 保留一位小数；weekday 0~4（周一~周五）
    { date: "11/24", weekday: 0, course: "线性代数", total: 28, present: 25,
      late: 0, early: 0, absent: 0, leave: 3, rate: 89.3, avgTime: "07:52" },
  ],
  students: [
    // status: ok | warn | bad；onLeave: 是否请假中
    { id: "S001", name: "张三", checkins: 2, late: 0, rate: 100.0, streak: 2,
      status: "ok", onLeave: false },
  ],
  latest: null, // 没有接龙位置数据时写 null
};
```

### 3. 有座位接龙时，填 `latest`

```js
  latest: {
    session: { /* 与最新那场 session 同结构，realtime: true */ },
    seats: [{ name: "孙政语", col: 3, row: 1, note: "靠门" /* 可选 */ }],
    leaveNames: ["齐桓"],
    rows: 6,                       // 教室总排数
    cols: ["左侧", "中左", "中右", "右侧"],
    timeLabel: "早八 · 08:00 接龙",
  },
```

- 列 `col`：0 左 / 1 中左 / 2 中右 / 3 右。
- 排 `row`：1 = 最前排；"倒数第 N 排" = `rows + 1 - N`；"最后两排"取倒数第二排。
- 歧义位置必须加 `note` 标记并在交付时告知用户；含义不清的位置**问用户**，不许猜。

### 4. 自检（打开页面前）

- [ ] `CUSTOM_DATA` 是合法 JS（`node --check src/js/custom_data.js` 通过）
- [ ] 每个学生 `checkins ≤ totalSessions`，`streak ≤ checkins`
- [ ] 每场 `present + late + early + absent + leave = total`
- [ ] 座位图人数 = 最新一场实到人数
- [ ] `students` 为空时页面只显示场次统计（这是合法状态，不是 bug）
- [ ] 离线双击打开 `index.html` 无 console 报错

### 5. 交付

告知用户：填了几场、几名、哪些歧义位置被标记了 `note`。

## 恢复空模板

删除或重命名 `src/js/custom_data.js`，刷新页面即回到"暂无签到数据"的空状态。
