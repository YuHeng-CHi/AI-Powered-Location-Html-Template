# 课堂签到小助手 · 正式发布版

校园课堂签到汇总系统（联网版）。Qt6 + C++17 + SQLite 单文件后端，配套 Web 前台、Web 后台管理与 Qt6 桌面控制台。

> 版本 **2.1.0** · 数据全部存放在本机 `data/attendance.db`，不出校园。

---

## 1. 这一版做了什么

| 能力 | 落地位置 |
| --- | --- |
| 前台签到报告（趋势 / 座位 / 排行 / 预警） | `web/index.html` |
| 登录与账号体系（PBKDF2 + Token） | `web/login.html`、`server/auth/**` |
| **后台管理 WebUI**（学生 / 场次 / 考勤 / 用户 / 数据库 / 日志 / 审计 / 设置 / 导入导出） | `web/admin.html` |
| **桌面控制台**（可视化数据库 + 可视化日志 + 一键启动 + 全功能管理） | `server/ui/**` |
| REST API（43 条路由） | `server/api/**` |
| 一键构建 / 一键启动 | `build.ps1`、`start.ps1`、`启动.bat` |

---

## 2. 快速开始

### 2.1 一键启动（推荐）

双击仓库里的 **`启动.bat`**，或执行：

```powershell
powershell -ExecutionPolicy Bypass -File start.ps1
```

首次运行会自动构建（需要 Qt6 + Visual Studio 的 MSVC 工具链），随后打开**桌面控制台**：

- 点左上角 **▶ 一键启动服务** 即可对外提供访问；
- 状态栏会显示监听地址与请求数；
- 控制台八个页签 = 后台管理的全部能力（见第 5 节）。

### 2.2 服务器部署（无界面）

```powershell
powershell -ExecutionPolicy Bypass -File start.ps1 -Headless -Port 8080
# 或双击 启动-无界面.bat
```

标准输出会打印本机/局域网访问地址、后台地址、数据库与日志路径。

### 2.3 访问地址

| 用途 | 地址 |
| --- | --- |
| 前台签到报告 | `http://<服务器>:8080/` |
| 后台管理 | `http://<服务器>:8080/admin.html` |
| 健康检查 | `http://<服务器>:8080/api/health` |

### 2.4 默认账号（**首次部署后请立即修改**）

| 账号 | 口令 | 角色 | 能做什么 |
| --- | --- | --- | --- |
| `admin` | `Admin@2026` | 管理员 | 前台报告 + 后台全部管理功能 |
| `teacher` | `Class@2026` | 教师 | 仅前台报告与导出 |

改密入口：后台管理 → **系统设置 → 修改我的密码**；或桌面控制台 → **用户 → 重置密码**。

> 登录页**不再**显示与填入任何默认口令。默认口令只写在这里与数据库种子中。

---

## 2.5 v2.1 新增的接口（面向未来接入）

已在代码里铺好、可直接调用的部分：

| 接口 | 作用 | 状态 |
| --- | --- | --- |
| `POST /api/checkin` | **渠道无关的统一签到入口**（manual/wechat/wps/geo），带幂等键、策略校验、事件留痕 | 可用 |
| `GET /api/checkin/events` | 签到事件流（谁、哪个渠道、为什么被拒） | 可用 |
| `GET /api/checkin/sources` | 渠道能力矩阵（自描述，给运维/前端看） | 可用 |
| `/api/admin/classrooms` | 教室与地理围栏 CRUD | 可用 |
| `/api/admin/clients` | 机器凭证（Bot/WPS 用）：创建/轮换/删除，明文只返回一次 | 可用 |
| `/api/admin/identities` | 外部身份绑定（微信 openid → 学生） | 可用 |
| `POST /api/integrations/wechat/webhook` | 微信回调：验签 + 规则意图解析 + 入出箱回执 | 契约完成，待配置 `wechat.token` |
| `POST /api/integrations/wps/import` · `GET .../export` | WPS 文档拉取/回写（规范化二维表） | 可用 |
| `GET /api/admin/integrations/outbox` | 集成出箱（待推给外部的事件） | 可用 |

> 时间窗、地理围栏、身份绑定、幂等与"不允许降级覆盖"等规则都在 `service/checkin_service.cpp`，
> 新增渠道时**不要再写另一条写库路径**。

---

## 3. 从演示版到正式发布版（本版改动清单）

### 3.1 演示内容已下线

| 演示行为 | 处理方式 |
| --- | --- |
| 登录页一键填入 `teacher/Class@2026`、`admin/Admin@2026` | **整块 HTML 注释保留**，`login.js` 中 `bindDemoAccounts()` 一并注释 |
| 登录页左侧「28 名同学 / 30 场 / 89.3%」硬编码指标 | 换成「实时同步 / 可导出 / 多端」等真实能力说明 |
| `index.html` 加载 `src/js/data.js` 生成假数据 | **script 标签注释保留**，页面只认 `/api/report` |
| 接口失败时回退 `generateDataset()` 伪造数据 | 已删除：失败只提示错误，绝不展示假数据 |
| `#btnReroll` 用随机种子「重新生成数据」 | 改为「刷新数据」，重新拉取服务端报告 |
| 「导入场次 CSV」只改浏览器内存（假导入） | 已下线；导入统一走后台管理，真正写库 |
| 导出 CSV 由浏览器拼字符串 | 改为服务端生成并带 `Content-Disposition` 下载 |
| 启动横幅打印演示账号 | 已移除 |

保留 `web/src/js/data.js` 文件本身但**不再加载**，便于离线演示时手动解注释。

### 3.2 数据修改与导出已移到后端

浏览器不再持有可变数据副本，所有写操作都经 REST API 落库，并写入 `audit_log`：

- 学生 / 场次 / 考勤 / 座位 / 用户：CRUD 接口；
- CSV 导入：服务端解析、校验、事务写入（学号/日期为 upsert 键）；
- CSV 导出：服务端生成（UTF-8 BOM，Excel 直接打开）；
- 数据库备份：`VACUUM INTO` 生成一致性快照。

---

## 4. 后台管理 WebUI（`/admin.html`）

侧栏十个入口，全部要求 `role=admin`（教师访问会被拦下并提示）：

| 页面 | 能做什么 |
| --- | --- |
| 总览 | 学生/场次/明细/用户/审计计数、最近一场、服务状态、快捷操作 |
| 学生名单 | 搜索、新增、编辑、删除（级联清理考勤与座位） |
| 考勤场次 | 分页列表、新建、编辑、删除、进入考勤录入 |
| 考勤录入 | 按人下拉标记 正常/迟到/早退/缺勤/请假，保存后自动重算场次统计 |
| 后台用户 | 新增、改显示名/角色、重置密码（强制下线）、删除；保证至少一个管理员 |
| 导入导出 | 5 类 CSV 导出；学生/场次 CSV 导入；数据库备份 |
| 数据库 | 8 张表的可视化浏览（结构 + 数据 + 分页）与**只读 SQL 控制台** |
| 运行日志 | 2 秒轮询增量日志，级别过滤、关键字过滤、暂停、清屏 |
| 操作审计 | 所有后台写操作留痕（操作人 / 动作 / 详情 / IP / 时间） |
| 系统设置 | 班级信息（影响前台标题与导出文件名）、改密、清理过期凭证 |

移动端可用：≤980px 侧栏折叠为换行导航，10 个入口全部可见。

---

## 5. Qt6 桌面控制台（`server/ui`）

`start.ps1` 默认打开；也可直接运行 `build\attendance_server.exe`。

| 页签 | 对应后台能力 |
| --- | --- |
| 总览 | 统计卡 + 最近一场 + 服务状态 + 快捷操作 |
| 运行日志 | 实时日志面板（级别/关键字过滤、暂停、清屏、另存为） |
| 数据库 | 表清单 + 实时数据行 + 表结构 + 只读 SQL + 导出当前表 CSV |
| 学生 | 增删改查 + CSV 导入导出 |
| 场次 | 增删改 + CSV 导入导出 + 双击进入考勤 |
| 考勤 | 场次下拉 + 逐人状态下拉 + 批量标记 + 保存并重算 |
| 用户 | 增删改 + 重置密码 + 最后一个管理员保护 |
| 设置 | 班级信息、备份数据库、清理过期凭证、打开数据/日志目录 |

顶栏常驻 **▶ 一键启动服务 / ■ 停止 / 打开浏览器 / 复制地址**，并显示监听地址与端口。
服务未启动时依然可以浏览和管理数据库（两者解耦）。

命令行参数：

```
--headless, -n        无界面模式
--host, -H <addr>     监听地址（默认读 data/config.json，缺省 0.0.0.0）
--port, -p <port>     监听端口（默认 8080）
--db, -d <path>       SQLite 路径
--web-root, -w <dir>  前端静态目录
--tab, -t <page>      控制台启动时打开的页签
                      overview|logs|database|students|sessions|attendance|users|settings
```

---

## 6. 构建

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1            # 自动探测 Qt6 与 MSVC
powershell -ExecutionPolicy Bypass -File build.ps1 -Clean     # 全新构建
powershell -ExecutionPolicy Bypass -File build.ps1 -QtDir "D:\Qt\6.8.0\msvc2022_64"
```

依赖：Qt 6.5+（`Core` / `Network` / `Sql` / `Widgets`）、CMake 3.21+、Ninja、MSVC 2019+。

---

## 7. 目录结构

```
online-version/
├─ server/
│  ├─ api/          REST 接口（api.cpp 公共 / admin_api.cpp 后台 / csv.*）
│  ├─ auth/         密码哈希、Token 会话
│  ├─ core/         配置、日志总线、运行态（被 API 与桌面端共用）
│  ├─ db/           SQLite 封装 + schema/seed + 按聚合拆分的 repository_*.cpp
│  ├─ service/      业务用例（报告 / 签到 / 意图解析 / 集成出箱）
│  ├─ http/         手写 HTTP/1.1 服务器、路由（支持 :id 路径参数）、静态文件
│  └─ ui/           Qt6 桌面控制台
├─ web/
│  ├─ login.html / index.html / admin.html
│  └─ src/{css,js,assets}
├─ data/            attendance.db、config.json、backups/
├─ logs/            server-YYYYMMDD.log
├─ tests/           release-smoke.ps1、CDP 截图/探针、legacy/
└─ docs/            API.md、UI-CONTRACT.md、测试报告.md
```

---

## 8. 配置与数据

`data/config.json`（桌面控制台首次启动服务时写入）：

```json
{ "host": "0.0.0.0", "port": 8080, "autoStartService": true, "openBrowserOnStart": false }
```

- 数据库：`data/attendance.db`（首次启动自动建表 + 种子数据）；
- 备份：`data/backups/attendance-YYYYMMDD-HHmmss.db`；
- 日志：`logs/server-YYYYMMDD.log`，按天滚动，同时在内存环形缓冲（4000 条）里供界面实时展示。

---

## 9. 安全要点

- 密码：PBKDF2-HMAC-SHA256，16 字节随机盐、120000 次迭代、常量时间比较；
- 会话：32 字节随机 Token，7 天（记住我）/ 12 小时（否则），改密即撤销该用户全部 Token；
- 登录限流：同 IP + 用户名 60 秒内 5 次失败后拒绝；
- SQL：全部参数化；数据库浏览的 SQL 控制台只允许 `SELECT/WITH/PRAGMA/EXPLAIN`；
- 静态资源：目录穿越防护、`nosniff` / `X-Frame-Options: DENY` / `Referrer-Policy: no-referrer`；
- 日志与响应不输出密码、Token 原文；数据库浏览里 `password_hash` 固定显示 `***`。

---

## 10. 验收

```powershell
powershell -ExecutionPolicy Bypass -File tests\release-smoke.ps1
```

会复制一份生产库到 `tests/tmp/` 上跑 67 项断言（公共接口、鉴权权限、报告自洽、后台 CRUD、
考勤重算、用户管理、日志、数据库、设置、导入导出、备份、改密注销），不动真实数据。

UI 回归：`node tests\cdp-admin.mjs`（后台逐页截图）与 `tests\capture-window.ps1`（桌面控制台截图）。

---

## 11. 常见问题

**端口被占用** → 控制台里改端口后重新启动，或 `-Port 8090`。
**手机打不开** → 监听地址用 `0.0.0.0`，并放行 Windows 防火墙。
**忘记管理员密码** → 桌面控制台 → 用户 → 选中账号 → 重置密码（需已登录的桌面端，本机可用）。
**想恢复演示版行为** → 解注释 `login.html` 的演示区块与 `index.html` 的 `data.js` 引用，
并恢复 `login.js` 里的 `bindDemoAccounts()`；生产环境请勿这样做。
