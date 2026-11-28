# AI-Powered-Location-Html-Template

**课堂签到汇总统计报告系统** —— 一个纯离线、手机优先的 HTML 单页模板，外加一套给 Build-AI 用的 `Build_Skills` 操作手册。

> 背景与设计目标见 [Description.md](Description.md)；历轮修改建议见 [docs/迭代记录.md](docs/迭代记录.md)。
> 适用场景：校园里"必须用 AI 生成、又不能联网部署"的形式主义任务 —— 把数据可视化模板做一次，之后每次只换数据。

## 特性

- **纯离线零依赖**：`index.html` 双击即开，没有 CDN、没有 npm 依赖、不发任何网络请求，数据不出本机。
- **手机优先**：单列布局 + "简要 / 详细"两档视图，桌面端自动放大为多列。
- **校园天气场景**：晴 / 阴 / 雨 / 雪四套天空渐变 + 61 号楼转角楼图（`width:100% + height:auto` 保持原始 3:1 比例，任何视口都不拉伸）；自动模式按日期与 6 小时时段轮换，也可手动切换。
- **雨雪物理引擎**（`src/js/sky.js` v4）：景深分层的雨线 + 阵风；雨滴带真实重力，撞到屋檐按表面法线反弹并溅起水花与涟漪；六角雪花旋转飘摆，屋檐积雪按落点累积成蓬松雪堆（含冰凌），停雪后融化；积雪/水花绘制在楼体层 `#roofFx`，不会穿过页面内容。算法参考 GitHub 开源实现（raindrop-fx / rainyday.js / physics-js / SnowSystemThreeJS）。
- **液态玻璃主题**：日间奶油白玻璃 / 夜间深空琥珀玻璃；自动（20:00–05:00）+ 浅色 / 深色手动三档，选择持久化在 `localStorage`。
- **数据可视化**：最新场次大卡、KPI（出勤率 / 到场 / 请假 / 缺勤）、座位分布图、出勤率趋势折线、状态分布环形图、每周出勤柱状图、周 × 星期热力图、预警名单、执行摘要、可排序排行榜。
- **数据通道**：页面可导出汇总 CSV、导入场次 CSV；`Build_Skills/excel_interface` 可把 Excel/CSV 转成页面自动加载的数据文件。
- **无构建步骤**：原生 HTML/CSS/JS，改完刷新即生效。

## 联网版（online-version/）

在纯离线模板之外，根目录的 `online-version/` 是一套可联网部署的完整版本：

- **后端**：C++ / Qt 6（Core + Network + Sql），基于 `QTcpServer` 手写 HTTP/1.1 服务，SQLite 持久化（QSQLITE 驱动），密码 PBKDF2-HMAC-SHA256 + Token 会话认证。
- **前端**：新增登录页 `web/login.html`（PC 两栏 / 手机单列响应式，与 `index.html` 同一套深海蓝 + 四时天空 + 液态玻璃视觉），报告主页改为登录后从 REST API 加载数据，并带用户信息与退出入口。
- **数据**：首次启动自动建库并写入 30 场签到、28 名学生、25 个座位的演示数据；报告由 SQL 聚合生成。
- **快速开始**（Windows + VS2022 + Qt 6）：

  ```powershell
  cd online-version
  powershell -ExecutionPolicy Bypass -File build.ps1
  powershell -ExecutionPolicy Bypass -File run.ps1
  # 浏览器打开 http://127.0.0.1:8080/ ，演示账号 teacher / Class@2026、admin / Admin@2026
  ```

详细说明见 [online-version/README.md](online-version/README.md)，接口与页面契约见 [docs/API.md](online-version/docs/API.md)、[docs/UI-CONTRACT.md](online-version/docs/UI-CONTRACT.md)。

## 快速开始

### 直接打开（主要方式）

双击 `index.html`，或拖进浏览器。`file://` 协议下全部功能可用：天气物理、图表渲染、CSV 导入导出都是本地计算。

### 本地静态服务器（可选）

需要一个 http 地址时（例如手机与电脑同局域网预览）：

```bash
node server.js              # 默认 0.0.0.0:7100
node server.js --port 8080  # 指定端口
npm run dev                 # 等价于 node server.js
```

`server.js` 是零依赖的静态服务器，仅用于开发预览。

## 目录结构

```text
.
├── index.html                # 页面骨架（唯一入口）
├── online-version/           # 联网版：C++/Qt6/SQLite 后端 + 登录页 + 报告页（见其 README）
├── src/
│   ├── css/style.css         # 主题变量、布局、液态玻璃、动画（手机优先）
│   └── js/
│       ├── data.js           # 演示数据生成器 + 真实名单 / 最新场次 / 座位；填数据只改这里
│       ├── charts.js         # 零依赖 Canvas 图表库（折线 / 环形 / 柱状 / 热力 / 迷你线）
│       ├── sky.js            # 天气物理引擎 v4（雨雪粒子、屋檐碰撞、落点积雪、楼体特效层）
│       ├── app.js            # 渲染与交互（时段主题、KPI、图表、表格、CSV 导入导出）
│       └── custom_data.js    # 占位：可选真实数据，由 excel_interface 覆盖生成
│                             # 为空注释时页面回退 data.js 的演示数据（保留占位避免 404）
├── assets/                   # 矢量化楼图 building_corner.svg 与校园照片
├── Build_Skills/             # 给 Build-AI 看的技能手册（不参与页面运行）
├── archive/                  # 历史版本与 AI 生成中间素材（见「归档策略」）
├── docs/                     # 项目文档（迭代记录）
├── server.js                 # 零依赖本地静态服务器（可选）
├── package.json              # 仅提供 npm run dev
├── demo_签到汇总.csv          # 示例数据：场次表 + 学生表两段式 CSV
├── 签到汇总.xlsx              # 示例导出结果（由 demo CSV 生成，Sheet「演示数据」）
├── Description.md            # 项目背景、目标与设计目标
├── LICENSE                   # MIT
└── README.md
```

## 数据契约

页面渲染依赖一个数据对象，结构如下（完整说明见 [Build_Skills/README.md](Build_Skills/README.md)）：

```js
{
  meta:     { className, teacher, period, totalSessions, totalStudents, generatedAt },
  sessions: [{ date, course, total, present, late, early, absent, leave, rate,
               weekday?, avgTime? }],   // weekday/avgTime 可选且页面暂不消费，CSV 通道不生成
  students: [{ id, name, checkins, late, rate, streak, status, onLeave }],  // status: ok | warn | bad
  latest:   { session, seats: [{ name, col, row, note? }], leaveNames, rows, cols, timeLabel }  // 座位数据可选
}
```

两条填数据通道：

1. **手工通道**：按 [Build_Skills/fill_template/SKILL.md](Build_Skills/fill_template/SKILL.md) 的 SOP 直接改 `src/js/data.js`。
2. **快通道**：`node Build_Skills/excel_interface/scripts/csv_to_datajs.mjs <输入.csv>` 生成 `src/js/custom_data.js`，页面优先加载它；清空该文件（保留占位注释）即恢复演示数据。

> `src/js/custom_data.js` 默认已放一个占位文件，因此首次打开不会出现 404；一旦写入真实数据，**请勿提交到公开仓库**（含真实姓名与签到记录）。

不确定字段含义时**必须问用户**，不允许猜测（见 [Build_Skills/collect_data/SKILL.md](Build_Skills/collect_data/SKILL.md)）。

## Build_Skills 技能索引

| 技能 | 职责 | 触发时机 |
| --- | --- | --- |
| [collect_data](Build_Skills/collect_data/SKILL.md) | 索要数据、校验合理性，不确定就问 | 用户没给数据或数据有歧义 |
| [fill_template](Build_Skills/fill_template/SKILL.md) | 填模板 SOP：改哪个文件哪个数组、每步自检 | 数据齐全且校验通过 |
| [excel_interface](Build_Skills/excel_interface/SKILL.md) | CSV → `custom_data.js` 一键转换（含校验） | 用户数据在 Excel / 表格里 |
| [export_excel](Build_Skills/export_excel/SKILL.md) | 汇总 CSV → `.xlsx` 存档 | 用户要求存档 / 多次统计合并 |
| [roast_user](Build_Skills/roast_user/SKILL.md) | 驳回不切实际的许愿，并给替代方案 | 用户许愿时 |

## 一次完整的使用流程

1. 用户给出签到数据（Excel / CSV / 接龙文字）。缺字段或含义不清 → 按 `collect_data` 提问，不猜。
2. 校验通过后二选一：快通道生成 `custom_data.js`，或手工改 `data.js`。
3. 打开 `index.html` 检查：数据、图表、座位图、手机端布局。
4. 需要交付文件时，页面点「导出汇总 CSV」，再用 `Build_Skills/export_excel` 转成 `.xlsx`。

## 开发约定

- **填数据**：只改 `src/js/data.js`（或生成 `custom_data.js`），不要动 `app.js` / `charts.js`。
- **换主题**：改 `src/css/style.css` 顶部的 `:root` 变量与 `body.night` 作用域变量。
- **加图表**：在 `charts.js` 加绘制函数，在 `app.js` 的 `renderAll` 链路里调用。
- **换楼图**：替换 `assets/building_corner.svg`（矢量已替换原位图 PNG）后，必须同步更新 `style.css` 的 `#buildingImg.building-scene` 宽高比与 `sky.js` 顶部注释里的碰撞面实测值（檐口 / 戗脊坐标）。
- **自检清单**（交付前）：每人签到次数 ≤ 总场次、连续 ≤ 签到次数、`实到 + 迟到 + 早退 + 缺勤 + 请假 = 应到`、座位图人数 = 实到人数、双击打开无 console 报错、手机宽度下不横向滚动。
- **大改版前先归档**：把当前版本复制到 `archive/vYYYY-MM-DD-<代号>/`，并在 [docs/迭代记录.md](docs/迭代记录.md) 记一条。

## 归档策略

| 位置 | 内容 | 说明 |
| --- | --- | --- |
| `archive/v2026-11-27-ginkgo-campus/` | 银杏校园版（旧版，无天气物理） | 保留回退能力，勿改 |
| `archive/v2026-11-27-ginkgo-campus.zip` | 同一旧版的压缩包 | 与目录内容基本一致 |
| `archive/gen-assets/` | AI 生成的中间素材（背景、楼体候选图，约 38 MB） | 仅作历史参考；**不建议随仓库分发**，可移出版本控制仅本地保留 |

> `.git` 约 38 MiB（其中 `archive/` 的历史 blob 占约 37 MiB）；完整 checkout 后磁盘占用约 86 MB。
> 如需减小体积：只删工作区文件并加 `.gitignore` 不会减小 clone 体积，彻底瘦身需要重写 Git 历史（会改变所有 commit hash）。

## 文档索引

| 文档 | 内容 |
| --- | --- |
| [Description.md](Description.md) | 项目背景、要做什么、当前设计目标 |
| [docs/迭代记录.md](docs/迭代记录.md) | 十轮修改建议的完整时间线（需求来源） |
| [Build_Skills/README.md](Build_Skills/README.md) | 数据契约与技能总览 |
| [README.md](README.md) | 本文件 |

## 许可

[MIT](LICENSE) © 2026 YuHneg Chi
