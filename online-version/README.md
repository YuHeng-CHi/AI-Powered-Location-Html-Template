# 课堂签到小助手 · 联网版（online-version）

**在原有「纯离线 HTML 单页模板」基础上，新增 C++ / Qt6 + SQLite 后端、登录页与账号会话体系，把签到汇总数据从页面内的演示 JSON 升级为「服务端计算、登录后可见、可局域网共享」的联网版本。**

> 版本：v1.0.0 · 最后更新：2026-11-27
> 接口契约：[docs/API.md](docs/API.md)（唯一接口契约） · UI 契约：[docs/UI-CONTRACT.md](docs/UI-CONTRACT.md) · 测试报告：[docs/测试报告.md](docs/测试报告.md)

---

## 1. 项目定位

- **离线版**（仓库根目录）：双击 `index.html` 即可打开的纯前端模板，数据全部内嵌在 `src/js/data.js`，零依赖、零网络请求。
- **联网版**（本目录）：保留离线版的全部视觉与图表能力（深海蓝主题 / 四时天空 / 61 号楼矢量化 SVG 楼体 / 液态玻璃 / 雨雪物理），新增：
  - 登录页 `login.html` 与 token 会话（记住我 7 天 / 否则 12 小时）；
  - C++17 / Qt6 后端 `attendance_server.exe`，手写 HTTP/1.1 服务 + 静态文件服务；
  - SQLite 持久化：用户、token、学生、场次、出勤记录、座位；
  - 全部报告数据由 SQL 聚合得出（`/api/report`），前端登录后拉取渲染；
  - 同一局域网内手机可访问；数据不出校园服务器。

适用场景：校园内网 / 本机 / 局域网演示，需要「有后端、有登录、数据集中在服务端」的课堂签到汇总看板。

### 天气物理引擎（sky.js v4）

参考并移植 GitHub 开源项目的核心算法（保持零依赖内联实现）：

| 项目 | 移植的算法 |
| --- | --- |
| [SardineFish/raindrop-fx](https://github.com/SardineFish/raindrop-fx) | 雨滴终端速度、真实重力加速度（≈2400 px/s²）、碰撞涟漪衰减 |
| [mubaidr/rainyday.js](https://github.com/mubaidr/rainyday.js) | 雨线拖尾、景深分层（近大远小） |
| [DrA1ex/physics-js](https://github.com/DrA1ex/physics-js) | 冲量式碰撞 + 恢复系数（屋檐法线反弹） |
| [SnowSystemThreeJS](https://github.com/ArthurClemens/SnowSystemThreeJS) | 雪花 8 字飘摆、风力拖拽、按落点堆积 |

- **雨**：景深分层的雨线、随风倾斜；撞屋檐后按表面法线反弹并溅起水花与涟漪，落到地面同样有水花。
- **雪**：六角雪花旋转飘摆（带光晕）；积雪按真实落点累积到檐口高度图，形成蓬松雪堆与屋檐冰凌，停雪后逐渐融化。
- **关键修复**：积雪与水花绘制在引擎自动创建的 `#roofFx` 楼体层 canvas（位于页面内容之下），不再是一条贯穿页面内容的白色粗线；`#weatherFx` 只负责空中的雨雪粒子。

---

## 2. 与离线版的差异

| 维度 | 离线版（仓库根目录） | 联网版（本目录） |
| --- | --- | --- |
| 入口 | `index.html` 双击即开 | `http://host:8080/` → 302 到 `login.html` |
| 数据来源 | `src/js/data.js`（页面内生成） | 服务端 SQLite + `GET /api/report`（需登录） |
| 登录 | 无 | 账号密码 + Bearer token（`/api/auth/login` 等） |
| 数据持久化 | 无（刷新恢复） | SQLite（默认 `data/attendance.db`，WAL） |
| 运行方式 | 浏览器直接打开 / 任意静态服务器 | 必须先启动 `attendance_server.exe` |
| 构建 | 无 | CMake + Ninja + MSVC + Qt6（`build.ps1`） |
| 手机访问 | 同 WiFi 静态预览 | 同 WiFi 登录后使用，支持手机布局 |
| 数据导入导出 | CSV 导入导出（本地） | 导出保持客户端；导入仅本地预览（不写服务器） |
| 安全 | 无（无服务端） | PBKDF2 密码、token 会话、登录限流、统一安全响应头、目录穿越防护、1 MiB 请求体上限 |

---

## 3. 架构

```text
浏览器（PC / 手机）
 ├─ login.html      登录页：表单校验、错误提示、已登录自动跳转
 │    └─ src/js/{sky,api,login}.js + css/{style,online,login}.css
 ├─ index.html      报告主页：顶栏用户信息、退出、刷新、导出、导入
 │    └─ src/js/{data,charts,sky,api,app}.js + css/{style,online}.css
 └─ HTTP/1.1（默认 0.0.0.0:8080，Connection: close）
          │
┌─────────┴──────────────────────────────────────────────────────────┐
│ attendance_server.exe（Qt6 控制台单进程）                            │
│  ├─ HttpServer        基于 QTcpServer 手写的 HTTP/1.1（无 QHttpServer）│
│  │    ├─ 路由优先：Router /api/*（health、auth、report）               │
│  │    ├─ 未命中 → StaticFileServer 提供 web/ 静态文件                 │
│  │    └─ 统一安全头 / 413 / 400 / 404 / 405 / OPTIONS 204            │
│  ├─ SessionManager    token 签发、校验、过期、注销（auth_tokens 表）   │
│  ├─ LoginThrottle     同 IP + 用户名 5 次失败 / 60 秒 → 429           │
│  └─ Database          Qt6::Sql + QSQLITE（WAL / 外键 / busy_timeout）  │
└────────────────────────────────────────────────────────────────────┘
```

- **进程模型**：单进程事件循环；每个 TCP 连接只处理一个请求，响应后关闭（`Connection: close`）。
- **HTTP 层**：请求头上限 64 KiB / 256 个；请求体上限 1 MiB（超限 413）；冲突的 Content-Length 视为请求走私并拒绝；支持 `GET / HEAD / POST / PUT / DELETE / OPTIONS`，`HEAD` 按 GET 处理但响应体为空。
- **静态资源**：`/` → 302 `/login.html`；正确 MIME；`Cache-Control: no-store`；不提供目录列表；解码后再做目录穿越判定（`..`、`%2e%2e`、反斜杠、`%00`、绝对路径、盘符等一律拒绝）。
- **统一响应头**（所有响应）：`X-Content-Type-Options: nosniff`、`X-Frame-Options: DENY`、`Referrer-Policy: no-referrer`、`Server: class-checkin-online/1.0.0`。

---

## 4. 目录结构

```text
online-version/
├── CMakeLists.txt              # Qt6 工程（Core / Network / Sql，C++17）
├── build.ps1                   # 一键构建（VS 环境 + CMake + Ninja）
├── run.ps1                     # 一键启动（自动补 Qt PATH，可选自动构建）
├── README.md                   # 本文档
├── docs/
│   ├── API.md                  # 接口契约（唯一来源）
│   ├── UI-CONTRACT.md          # UI / 文件归属 / 验收清单
│   └── 测试报告.md             # 构建与验收报告（阶段 2 产出）
├── tests/
│   ├── e2e.ps1                 # 端到端验收（51 项断言，PASS/FAIL + 退出码）
│   ├── screenshot.ps1          # 截图验收（Edge headless + CDP）
│   ├── cdp-shot.mjs            # Node CDP 辅助：截登录页 / 注入 token 截主页，并采集 UI 检查
│   └── screenshots/            # 截图输出（login-desktop/mobile、index-desktop/mobile）
├── web/                        # 前端静态资源（由后端直接托管）
│   ├── index.html              # 报告主页（联网改造版）
│   ├── login.html              # 登录页
│   ├── assets/                 # 校园照片 + 矢量化楼图 building_corner.svg
│   └── src/
│       ├── css/                # style.css / online.css / login.css
│       └── js/                 # data.js / charts.js / sky.js / api.js / app.js / login.js
├── server/                     # C++17 / Qt6 后端源码
│   ├── main.cpp                # 命令行解析、启动横幅、服务装配
│   ├── http/                   # HTTP/1.1 手写实现 + 路由 + 静态文件
│   ├── auth/                   # PBKDF2 密码、token 会话
│   ├── db/                     # SQLite 建表迁移 + 确定性种子数据
│   └── api/                    # /api/* 全部接口实现
├── data/                       # 运行时 SQLite 数据库（首次启动自动创建，已 gitignore）
└── build/                      # 构建产物（已 gitignore）
```

---

## 5. 技术栈

| 层 | 技术 |
| --- | --- |
| 后端语言 | C++17 |
| 后端框架 | Qt 6.5+（本项目验证 Qt 6.12.0 msvc2022_64）：Core / Network / Sql；无 QHttpServer 模块，HTTP/1.1 基于 `QTcpServer` 手写 |
| 数据库 | SQLite（`QSQLITE` 驱动），WAL 日志模式 |
| 认证 | PBKDF2-HMAC-SHA256（120000 迭代）+ 随机 token 会话 |
| 前端 | 原生 HTML / CSS / JavaScript（ES2020，无框架、无 CDN、无构建） |
| 构建 | CMake 3.21+（实测 4.4.4）+ Ninja 1.12 + MSVC（实测 VS 2026 19.51） |
| 脚本 | Windows PowerShell 5.1（脚本均保存为 UTF-8 with BOM） |
| 验收工具 | PowerShell 5.1 + .NET HttpClient；Edge 158 headless；Node 26（CDP，仅测试用） |

---

## 6. 环境要求

- **Windows 10 / 11 x64**（PowerShell 5.1 可用即可）。
- **Visual Studio 2022 或更新版本**，安装「使用 C++ 的桌面开发」工作负载（MSVC x64 工具链）。
- **Qt 6.5 或更新版本**，msvc2022_64 套件，包含 Core / Network / Sql 模块与 SQLite 驱动；本项目默认路径：
  `D:\AAA_Software\Qt\6.12.0\msvc2022_64`（可用 `-QtDir` 或环境变量 `CMAKE_PREFIX_PATH` 覆盖）。
- **CMake ≥ 3.21**、**Ninja**（Qt 安装包自带 `Tools\Ninja` 亦可）。
- 可选：**Node.js 18+**（仅 `tests/screenshot.ps1` 的 CDP 截图需要；实测 Node 26.7.0）。
- 可选：**Microsoft Edge / Chrome**（截图验收用，实测 Edge 158）。

> ⚠️ Windows PowerShell 5.1 读取无 BOM 的 UTF-8 `.ps1` 会按 ANSI 解码并可能解析失败；本仓库所有 `.ps1` 均带 UTF-8 BOM，编辑时请保持。

---

## 7. 构建

在 `online-version` 目录执行：

```powershell
# 一键构建（输出到 online-version\build\attendance_server.exe）
powershell -ExecutionPolicy Bypass -File build.ps1

# 清理后重建
powershell -ExecutionPolicy Bypass -File build.ps1 -Clean

# 自定义构建目录 / Qt 路径
powershell -ExecutionPolicy Bypass -File build.ps1 -BuildDir build -QtDir "D:\AAA_Software\Qt\6.12.0\msvc2022_64"
```

`build.ps1` 参数：

| 参数 | 默认值 | 说明 |
| --- | --- | --- |
| `-BuildDir` | `build` | 构建目录（相对 online-version） |
| `-Config` | `Release` | CMake 构建类型 |
| `-QtDir` | `D:\AAA_Software\Qt\6.12.0\msvc2022_64` | Qt 6 安装目录（也读 `CMAKE_PREFIX_PATH`） |
| `-VsDevCmd` | 自动探测 | Visual Studio 的 `VsDevCmd.bat` 路径 |
| `-Clean` | 关 | 先删除构建目录 |

等价的手动命令（需在 VS 开发者命令提示符中）：

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="D:\AAA_Software\Qt\6.12.0\msvc2022_64"
cmake --build build
```

---

## 8. 运行与访问

```powershell
# 一键启动（默认 0.0.0.0:8080，首次启动自动建库并写入种子数据）
powershell -ExecutionPolicy Bypass -File run.ps1

# 指定端口 / 数据库 / 监听地址；-NoBuild 表示未构建时不自动构建
powershell -ExecutionPolicy Bypass -File run.ps1 -Port 8080 -HostAddress 0.0.0.0 -Db "data\attendance.db" -NoBuild
```

启动成功后会打印：本机访问地址、局域网地址、静态目录、数据库路径、路由数量（演示账号提示，不含明文密码）。

> 也可以直接运行 `build\attendance_server.exe`：
> `attendance_server.exe --host 0.0.0.0 --port 8080 --db data\attendance.db --web-root web`
> 运行前需把 Qt 的 `bin` 目录加入 `PATH`（`run.ps1` 已自动处理）。

### 访问方式

- **本机**：浏览器打开 `http://127.0.0.1:8080/`，会自动 302 到 `/login.html`。
- **手机 / 同局域网电脑**：与电脑连同一个 WiFi，打开启动横幅里的「局域网」地址，如 `http://192.168.1.23:8080/`（首次可能需要在 Windows 防火墙允许该程序的「专用网络」访问）。
- 访问 `/index.html` 但未登录 / token 失效时，前端会自动跳转登录页。
- 按 `Ctrl+C` 停止服务；数据库文件在服务正常停止后再复制备份最稳妥（WAL 模式会产生 `-wal` / `-shm` 临时文件）。

---

## 9. 演示账号

| 用户名 | 密码 | 显示名 | 角色 |
| --- | --- | --- | --- |
| `teacher` | `Class@2026` | 王老师 | teacher（教师） |
| `admin` | `Admin@2026` | 管理员 | admin（管理员） |

- 账号仅在**首次建库**时写入（已有 users 数据则不再写入，幂等）；密码以 PBKDF2 哈希 + 随机盐存储，不保存明文。
- 账号密码属于**演示环境**默认值；正式部署前请修改默认密码（见第 12 节与 FAQ）。
- 当前版本没有「修改密码 / 用户管理」界面，账号体系面向单班演示场景。

---

## 10. API 一览（简表）

所有接口返回 JSON（UTF-8），统一错误体：`{ "ok": false, "error": "<机器码>", "message": "<中文提示>" }`；
受保护接口需请求头 `Authorization: Bearer <token>`；响应为 `Cache-Control: no-store`。

| 方法 | 路径 | 鉴权 | 说明 |
| --- | --- | --- | --- |
| GET | `/api/health` | 否 | 健康检查：`ok/service/version/time` |
| POST | `/api/auth/login` | 否 | 登录，返回 `token / expiresAt / user`；支持 `remember` |
| GET | `/api/auth/me` | 是 | 当前登录用户 |
| POST | `/api/auth/logout` | 是 | 注销当前 token（幂等，始终 200） |
| GET | `/api/report` | 是 | ★ 前端主数据：`meta / sessions / students / latest` |
| GET | `/api/report/sessions?limit=N` | 是 | 场次列表（默认 30，1–200） |
| GET | `/api/report/students?limit=N` | 是 | 学生列表（默认 28，1–200） |

错误码：`400 bad_request`、`401 invalid_credentials`、`401 unauthorized`、`404 not_found`、`405 method_not_allowed`、`429 too_many_attempts`、`413 payload_too_large`、`500 internal_error`。
字段与数据结构详见 [docs/API.md](docs/API.md)。

---

## 11. 数据库与种子数据

### 位置与配置

- 默认路径：`<web 根目录>/../data/attendance.db`，即本目录下 `data/attendance.db`（可用 `--db` / `run.ps1 -Db` 指定）。
- 首次启动自动创建目录、建表、写入种子数据；已有 users 数据时跳过种子（幂等）。
- 连接参数：`PRAGMA foreign_keys = ON`、`journal_mode = WAL`、`busy_timeout = 5000`、`synchronous = NORMAL`。

### 表结构概览

| 表 | 用途 | 关键字段 / 约束 |
| --- | --- | --- |
| `users` | 登录用户 | id、username 唯一、password_hash、salt、iterations(120000)、display_name、role ∈ admin/teacher/student、created_at、last_login_at |
| `auth_tokens` | 登录会话 | token 主键、user_id（外键）、created_at、expires_at、user_agent、ip |
| `students` | 学生名单 | id、student_no 唯一、name |
| `checkin_sessions` | 签到场次 | id、date 唯一、course、total、present、late、early、absent、leave_count、rate、avg_time、weekday、realtime；CHECK 出席数之和 = total |
| `attendance_records` | 出勤记录 | session_id + student_id 唯一、status ∈ present/late/early/absent/leave；外键级联 |
| `session_seats` | 最新场座位接龙 | session_id + student_id 唯一、col ∈ 0–3、row ∈ 1–6、note；外键级联 |

索引：`auth_tokens(user_id)`、`auth_tokens(expires_at)`、`attendance_records(session_id)`、`attendance_records(student_id)`、`session_seats(session_id)`。

### 种子数据（首次建库写入，确定性生成，重复建库结果一致）

- **用户 2 个**：teacher（王老师）、admin（管理员）。
- **学生 28 人**：真实名单与顺序取自 `web/src/js/data.js` 的 `ROSTER_NAMES`；学号从 `2024010101` 起递增到 `2024010128`。
- **场次 30 场**：2026-10-19 起每工作日一场共 29 场历史场（出勤率在 78%–100% 波动，确定性伪随机）+ 1 场 2026-11-27「线性代数」最新真实场（total 28、present 25、leave 3、rate 89.3、realtime=true）。
- **出勤记录 840 条**（30 场 × 28 人）：历史场按学生出勤画像确定性分配 present/late/early/absent，且与每场统计完全一致；最新场请假名单固定为 **齐桓、张璨、李冠葶**，其余 25 人到场。
- **座位 25 条**：最新场到场同学座位（col 0–3 / row 1–6），含备注「江昱 · 约位」「郭滨榕 · 靠门」；请假学生不排座。
- 种子数据自洽由代码校验（席位/统计/到场人数），可通过 e2e 的 C 组断言复核。

### 重置数据库

```powershell
# 停止服务后删除数据库（连同 WAL/SHM），下次启动自动重建并重新写入种子数据
Remove-Item data\attendance.db, data\attendance.db-wal, data\attendance.db-shm -Force -ErrorAction SilentlyContinue
```

---

## 12. 安全设计

- **密码存储**：PBKDF2-HMAC-SHA256，随机 16 字节 salt，迭代 120000，输出 32 字节，全部十六进制存储；校验使用常量时间比较，避免时序侧信道。
- **会话 token**：`QRandomGenerator::system()` 生成 32 字节随机数 → 64 位十六进制；服务端 `auth_tokens` 表保存；`remember=true` 有效期 7 天，否则 12 小时；缺失/无效/过期统一 401 `unauthorized`。
- **登录限流**：同一 IP + 用户名 60 秒内失败 5 次 → 429 `too_many_attempts`（防止暴力破解；成功登录清零）。
- **防用户枚举**：用户名不存在与密码错误返回完全相同的 `401 invalid_credentials` 提示。
- **SQL 安全**：全部查询使用 `QSqlQuery::prepare + addBindValue`，禁止拼接用户输入；错误只返回 500 `internal_error`，不泄露 SQL/堆栈。
- **请求限制**：请求体上限 1 MiB（超限 413）；请求头上限 64 KiB / 256 个；冲突 Content-Length 拒绝（防请求走私）；读取超时与客户端断开安全释放。
- **静态资源安全**：目录穿越（`..` / 编码 / 反斜杠 / `%00` / 绝对路径）一律 403 或 404；不提供目录列表；符号链接解析后再校验根目录。
- **统一安全响应头**：`nosniff` / `DENY` / `no-referrer` / 静态 `no-store`。
- **日志脱敏**：访问日志只记录「客户端 IP + 方法 + 路径 + 状态码 + 耗时」，不记录请求头与请求体（密码、token 不落日志）；启动横幅不输出明文密码。
- **生产部署建议**：
  1. **立即修改默认演示密码**（当前版本无改密 UI：可修改 `server/db/database.cpp` 种子后删除数据库重建，或用 SQLite 工具更新 users 表的 password_hash/salt/iterations）。
  2. 用 Nginx / Caddy 反向代理并启用 **HTTPS**（本项目 HTTP 层不直接处理 TLS）。
  3. 仅内网/本机使用时用 `--host 127.0.0.1` 限制监听地址，并按需配置防火墙。
  4. 定期备份数据库、清理过期 token（过期 token 校验时即拒绝，可扩展定时清理 `purgeExpiredTokens`）。
  5. 演示环境之外请移除/替换演示账号提示。

---

## 13. 测试与验收

### 端到端验收（推荐先跑）

```powershell
powershell -ExecutionPolicy Bypass -File tests\e2e.ps1
```

脚本会自动：检查/构建可执行文件 → 用临时数据库 `.dsh-tmp/qa/test.db` + 端口 18080（占用时自动换空闲端口）启动后端 → 轮询 `/api/health` → 逐项断言 → 强杀进程 → 输出 PASS/FAIL 汇总与退出码（全 PASS 为 0）。共 **51 项断言**：

- **A 健康检查**：200/ok/service/version/time，JSON 与三项安全头；
- **B 认证鉴权**：401 未授权、错误密码、防枚举同提示、400 参数校验、登录成功 token 64 hex / 7 天与 12 小时过期、admin 角色、me、伪造 token、注销后失效与幂等；
- **C 报告数据**：meta/sessions/students/latest 结构与类型、30 场升序、每场计数自洽与 rate、28 人名单/学号/排序/status 规则、交叉统计、latest 座位 25 / 请假名单 / 四列 / 时间标签；
- **D 子接口**：limit=5、默认、超上限、未鉴权 401；
- **E 静态与路由**：`/` 302、登录页/主页内容与脚本顺序、CSS/JS/JPG MIME、`/src/css/building.css` 引用 `/assets/building_corner.svg`（image/svg+xml、>5MB、无位图）、HEAD、404/405、目录穿越六种写法、安全响应头；
- **F 安全健壮**：>1MB → 413、SQL 注入尝试、超长字段 400、错误响应不泄露、异常后仍健康；
- **G 并发**：20 个 `/api/health` 并发全部 200；
- **H 日志安全**：访问日志不含密码/token/Authorization（启动横幅演示提示单独识别）。

结果写入 `.dsh-tmp/qa/e2e-results.txt`。可选参数：`-Port`、`-BuildDir`、`-NoBuild`、`-BaseUrl`（对已启动服务跑断言）。

### 截图验收

```powershell
powershell -ExecutionPolicy Bypass -File tests\screenshot.ps1
```

- 用 **Edge 158 headless + Chrome DevTools Protocol**（Node 内置 WebSocket / fetch，零第三方依赖）驱动：
  1. 登录页在桌面 1440×900、手机 390×844（另含 375×812 / 360×800 / 320×568 多宽度检查）截图并采集布局指标；
  2. 在登录页同源调用 `/api/auth/login` 注入 token 到 `localStorage`，打开 `index.html` 等待 `/api/report` 渲染完成后截已登录主页桌面 / 手机；
- 自动检查（共 **31 项**）：横向溢出与关键元素裁切（320/360/375/390/1440）、顶栏用户名/角色、接口错误横幅、数据同步状态、页面 console 报错、网络资源错误、4 张截图尺寸；
- 说明：Edge 命令行 `--screenshot` 会捕获 CSS 过渡中间态（天空层淡入未完成），因此最终截图统一由 CDP 会话在真实等待后截取；
- 输出到 `tests/screenshots/`（login-desktop/mobile、index-desktop/mobile），结果写入 `.dsh-tmp/qa/screenshot-results.txt`；
- 需要后端已构建（`-BaseUrl` 可对已启动服务截图；`-StaticOnly` 仅截登录页；无 Node 时退化为 `--screenshot` 兜底）。

### 手工回归清单

- [ ] 登录页：错误密码中文提示、后端未启动网络提示、加载态不重复提交、密码可见切换、记住我；
- [ ] 登录成功进入主页并显示当前用户；退出回到登录页；未登录直接访问 `index.html` 自动跳登录页；
- [ ] 主页「刷新数据」可重新拉取；导出 CSV 可用；导入 CSV 提示「仅本地预览」；
- [ ] 天气 / 玻璃切换在登录页与主页均可用且状态一致（`localStorage`）；
- [ ] 手机宽度（390/375/360/320）无横向滚动、无文字溢出；
- [ ] 浏览器控制台无 JS 报错。

最终构建结果、验收数据与截图结论见 [docs/测试报告.md](docs/测试报告.md)。

---

## 14. 常见问题（FAQ）

**Q1：端口 8080 被占用怎么办？**
用 `run.ps1 -Port 8090`，或直接给 exe 传 `--port 8090`。测试脚本会自动改用空闲端口。

**Q2：构建报「找不到 Qt6」/「Qt6Config.cmake 不存在」？**
用 `-QtDir` 指定 Qt 安装目录（需包含 `lib\cmake\Qt6\Qt6Config.cmake`），或设置环境变量 `CMAKE_PREFIX_PATH`。

**Q3：构建报「找不到 Visual Studio 的 VsDevCmd.bat」？**
安装 VS 的「使用 C++ 的桌面开发」工作负载，或用 `-VsDevCmd` 指定 `VsDevCmd.bat` 路径。

**Q4：启动报「找不到前端静态目录（需要包含 login.html 的 web 目录）」？**
用 `--web-root <online-version>\web` 显式指定；或把 exe 放在 `online-version\build` 下（会在 exe 同级的 `web`、`../web` 等候选位置自动查找）。

**Q5：启动报 Qt 平台插件 / SQLite 驱动缺失？**
确保 Qt 的 `bin` 在 `PATH`（`run.ps1` 已处理），且 `plugins\sqldrivers\qsqlite.dll` 存在；也可设置 `QT_PLUGIN_PATH` 指向 Qt 的 `plugins` 目录。

**Q6：浏览器打开是 404 / 空白页？**
确认启动横幅里的「静态目录」指向本目录的 `web`（包含 `login.html` / `index.html`），且 URL 为 `http://127.0.0.1:端口/`。

**Q7：登录一直失败？**
确认使用种子账号（teacher / Class@2026、admin / Admin@2026，注意大小写与 @ 符号）；连续输错 5 次会返回 429，请等待 1 分钟；若修改过数据，可删除数据库重建种子。

**Q8：控制台中文乱码？**
服务端与脚本均已切换 `chcp 65001` / UTF-8 输出；若在旧终端仍乱码，属终端编码问题，不影响浏览器访问与数据。日志文件为 UTF-8。

**Q9：PS 5.1 运行 `.ps1` 报「意外的标记」？**
脚本必须保存为 **UTF-8 with BOM**（本仓库已处理）；自己编辑保存时请勿去掉 BOM，或改用 PowerShell 7。

**Q10：数据库损坏 / 想恢复演示数据？**
停止服务后删除 `data\attendance.db`（以及 `-wal` / `-shm`），重新启动会自动重建。

**Q11：手机打不开页面？**
确认手机与电脑同一局域网、监听地址为 `0.0.0.0`、Windows 防火墙允许该程序（专用网络），并访问启动横幅中的局域网 IP 地址（不要用 127.0.0.1）。

**Q12：如何改成自己的班级 / 名单 / 场次？**
当前版本数据由 `server/db/database.cpp` 的种子函数生成：修改名单 / 场次 / 座位常量后删除数据库重建即可；后续可扩展为管理端录入接口。

---

## 15. 相关文档与许可

| 文档 | 内容 |
| --- | --- |
| [docs/API.md](docs/API.md) | 接口契约（唯一来源）：请求/响应、错误码、安全要求 |
| [docs/UI-CONTRACT.md](docs/UI-CONTRACT.md) | UI 契约：登录页/主页要求、文件归属、验收清单 |
| [docs/测试报告.md](docs/测试报告.md) | 构建、e2e、截图验收结果与已知限制 |
| [tests/e2e.ps1](tests/e2e.ps1) / [tests/screenshot.ps1](tests/screenshot.ps1) | 自动化验收脚本 |
| [../README.md](../README.md) | 离线版（原始 HTML 模板）说明 |
| [../Description.md](../Description.md) | 项目背景与设计目标 |

本目录代码遵循仓库根目录 [MIT](../LICENSE) 许可。

---

## 附：当前验收状态（2026-11-27）

- 构建：`build.ps1` 成功产出 `build\attendance_server.exe`（Qt 6.12.0 / MSVC 19.51 / Ninja 1.12）。
- 端到端：`tests/e2e.ps1` **51 / 51 PASS**（真实后端 + 临时数据库，耗时约 4 秒）。
- 截图验收：`tests/screenshot.ps1` **31 / 31 PASS**（login-desktop/mobile、index-desktop/mobile 共 4 张；含 320/360/375/390 多宽度无溢出检查、0 console 报错）。
- 详细环境、51 项用例表、截图结论、已知限制：[docs/测试报告.md](docs/测试报告.md)。
