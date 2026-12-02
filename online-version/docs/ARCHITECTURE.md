```
server/
├─ main.cpp                  进程入口：GUI / --headless 分流
├─ app/                      装配层（唯一知道"如何把零件拼起来"的地方）
│  └─ services.*             数据库 → 仓库 → 服务 → ApiContext，headless 与桌面端共用
├─ core/                     与业务无关的底座
│  ├─ config.*               路径解析 + data/config.json
│  ├─ logging.*              日志总线（内存环形缓冲 + 按天文件）
│  ├─ runtime.*              进程运行态：监听状态、请求计数
│  └─ version.h              版本号唯一来源
├─ domain/                   纯领域（没有 I/O，可直接单测）
│  ├─ models.h               所有跨层结构体（StudentRow / SessionRow / CheckinEventRow …）
│  ├─ attendance_rules.*     出勤率、状态分级、状态强弱（阈值只在 .h 里）
│  ├─ checkin.h/.cpp         签到渠道、请求/结果、拒绝码（渠道无关契约）
│  └─ geo.*                  经纬度、球面距离、围栏判定
├─ db/                       持久化（SQL 唯一出处）
│  ├─ database.*             连接、PRAGMA、备份
│  ├─ schema.*               建表 + 增量补列（全部可重复执行）
│  ├─ seed.*                 首次建库的种子数据与生成器
│  ├─ repository.h           接口总表（按业务分组，看声明即知能力）
│  ├─ repository_detail.h    仅 db/ 内部使用的 SQL 工具与行映射
│  └─ repository_*.cpp       按聚合拆分：students / sessions / attendance / users
│                            / admin / browse / report / import / checkin
├─ auth/                     password（PBKDF2）、session（用户 Token）、api_key（机器凭证）
├─ service/                   业务用例
│  ├─ report_service.*       报表组装（SQL 在 db/repository_report.cpp）
│  ├─ checkin_service.*      统一签到入口：幂等 / 策略 / 写库 / 发事件
│  ├─ intent_parser.*        自然语言 → 签到意图（规则实现 + 大模型输出硬约束）
│  └─ integration_service.*  集成出箱（WPS / 微信回执的待发队列）
├─ api/                      HTTP 契约
│  ├─ api_context.*          依赖集合 + 调用者身份 + 守卫 + 审计
│  ├─ api_common.*           响应信封、请求解析、CSV 行解析
│  ├─ serialize.*            领域对象 → JSON
│  ├─ routes.h               路由注册总表（一张表看完接口面）
│  ├─ router_registry.cpp    汇总注册
│  └─ routes_*.cpp           按资源拆分：public / admin_data / admin_users
│                            / admin_ops / checkin
├─ http/                     传输层（手写 HTTP/1.1 + 路由 + 静态文件）
└─ ui/                       Qt6 桌面控制台
   ├─ main_window.* / service_controller.*   窗口骨架与服务生命周期
   ├─ log_panel.* / database_browser.*       可视化日志 / 可视化数据库
   ├─ page_common.* + page_*.cpp             学生 / 场次 / 考勤 / 用户 四屏
   ├─ dialogs.*                              通用表单弹窗
   └─ theme.*                                样式表与配色
```

## 2.1 本次重构的对照表

| 重构前 | 重构后 | 说明 |
| --- | --- | --- |
| `api/api.cpp`（658 行，路由 + 报表 SQL + CSV 混在一起） | `api/routes_public.cpp` + `service/report_service.cpp` + `db/repository_report.cpp` | 报表聚合下沉到 db，路由只剩契约 |
| `api/admin_api.cpp`（1005 行，31 个 handler） | `api/routes_admin_data.cpp` / `_users.cpp` / `_ops.cpp` | 按资源拆分，单文件 170~560 行 |
| `db/repository.cpp`（1332 行，一个类塞满所有 SQL） | 9 个 `db/repository_*.cpp` + `repository_detail.h` | 按聚合拆分，单文件 40~490 行 |
| `db/database.cpp`（735 行，连接 + 建表 + 种子混在一起） | `database.cpp` / `schema.cpp` / `seed.cpp` | 生命周期、结构、种子分离 |
| `ui/data_pages.cpp`（1045 行，4 个页面同一个文件） | `ui/page_students/sessions/attendance/users.cpp` + `page_common.*` | 一屏一文件 |
| 结构体散落在各文件 | `domain/models.h` 统一定义 | 跨层只用一份定义 |
| 出勤阈值 90/65 散落在 SQL 与路由 | `domain/attendance_rules.h` | 规则集中、可单测 |
| 每个 handler 各自捕获 4~5 个引用 | `ApiContext` | 新增服务不用改所有 handler |
# 架构说明（正式发布版 v2）

> 目标：让人能在 10 分钟内看懂「一个请求怎么走完」，并在不碰核心代码的前提下接新渠道。
> 阅读顺序建议：本文 → `docs/API-DESIGN.md`（接口契约）→ `docs/API.md`（当前实现）。

## 1. 分层与依赖方向

```
        ┌──────────────────────────────────────────────┐
        │  ui/        Qt6 桌面控制台                     │  直接调用 service / db
        ├──────────────────────────────────────────────┤
web/ ──►│  api/       HTTP 路由（解析 / 鉴权 / 序列化）   │
        │            只依赖 service，不写 SQL            │
        ├──────────────────────────────────────────────┤
        │  service/   业务用例（编排、事务、策略、事件）   │
        ├──────────────────────────────────────────────┤
        │  domain/    纯领域（模型、规则、签到契约）      │  不依赖 Qt SQL / HTTP
        │  db/        持久化（SQL 唯一出处）             │
        ├──────────────────────────────────────────────┤
        │  core/      config / logging / runtime         │
        │  auth/      password / session / api_key       │
        └──────────────────────────────────────────────┘
```

依赖规则（Code Review 时按这条卡）：

| 层 | 允许依赖 | 禁止 |
| --- | --- | --- |
| `api/` | `service/`、`domain/`、`http/`、`api_common` | 直接写 SQL、直接开事务 |
| `service/` | `db/`、`domain/`、`core/` | 依赖 `http/`、`api/`、`ui/` |
| `db/` | `domain/`、`core/` | 业务判断（阈值、策略） |
| `domain/` | 标准库 + QtCore 纯类型 | 任何 I/O |
| `ui/` | `service/`、`db/`、`core/` | 绕过 service 直接改表 |

判据一句话：**SQL 只在 `db/`，阈值与策略只在 `domain/` 与 `service/`，`api/` 只做三件事：解析、鉴权、序列化。**

## 2. 目录地图

```
server/
├─ main.cpp                  进程入口：GUI / --headless 分流，组装依赖
├─ core/                     与业务无关的底座
│  ├─ config.*               路径解析 + data/config.json（监听参数）
│  ├─ logging.*              日志总线（内存环形缓冲 + 按天文件），桌面/网页共用
│  └─ runtime.*              进程运行态：监听状态、请求计数、版本
├─ domain/                   纯领域模型与规则（没有 I/O）
│  ├─ models.h               StudentRow / SessionRow / AttendanceRow / UserRow / AuditRow …
│  ├─ attendance_rules.*     出勤率、状态分级、按明细反算场次统计
│  ├─ checkin.h              签到渠道、请求、结果、证据、错误码（渠道无关）
│  └─ geo.*                  经纬度、球面距离、地理围栏判定
├─ db/                       持久化（SQL 唯一出处）
│  ├─ database.*             连接、PRAGMA、备份
│  ├─ schema.*               建表与迁移（可重复执行）
│  ├─ seed.*                 首次建库的种子数据
│  ├─ repository.h           聚合接口（按业务分组，声明即目录）
│  └─ repository_*.cpp       按聚合拆分的实现，每个文件一个业务域
├─ auth/                     认证
│  ├─ password.*             PBKDF2 + 常量时间比较
│  ├─ session.*              用户 Token 会话
│  └─ api_key.*              机器凭证（Bot / WPS 集成用）
├─ service/                  业务用例
│  ├─ report_service.*       报告聚合（把 SQL 查询拼装成人看的报表）
│  ├─ checkin_service.*      统一签到入口：幂等、身份解析、策略、写库、发事件
│  ├─ intent_parser.*        自然语言 → 签到意图（规则实现 + 大模型实现占位）
│  └─ integration_service.*  集成出箱（WPS / 微信推送的待发事件）
├─ api/                      HTTP 契约
│  ├─ api_context.h          一次请求可见的全部依赖（替代到处捕获 4 个引用）
│  ├─ api_common.*           响应构造、请求解析、鉴权守卫、审计
│  ├─ routes.h               所有 registerXxxRoutes 的声明（一张表看懂接口面）
│  └─ routes_*.cpp           按资源拆分的路由实现
├─ http/                     传输层（手写 HTTP/1.1）
└─ ui/                       Qt6 桌面控制台（页签一文件一屏）
```

## 3. 一次请求的完整路径

以「保存考勤」为例：

```
PUT /api/admin/sessions/30/attendance
  ↓ http/http_server.cpp      解析字节流 → HttpRequest
  ↓ http/router.cpp           匹配 /api/admin/sessions/:id/attendance，填入 pathParams{id=30}
  ↓ api/routes_admin_sessions.cpp
       1) resolveCaller()      Bearer token → AuthUser
       2) requireAdmin()       角色不足直接 403
       3) parseJsonObject()    请求体 → QJsonObject（失败 400）
  ↓ service/attendance_service
       4) 校验状态白名单、事务写入明细
       5) domain/attendance_rules 反算 present/late/…/rate
       6) 写 audit_log + 投递 integration outbox
  ↓ db/repository_attendance.cpp  仅执行 SQL
  ↓ api 序列化                     → { ok:true, session:{...} }
```

这条路径也解释了新增接口的做法：**路由只做 1-3，业务写在 service，SQL 写在 db。**

## 4. 数据模型

```
users ──< auth_tokens                登录会话
  └────< api_clients                机器凭证（Bot / WPS）

students ──< attendance_records >── checkin_sessions
   │                                   │
   │                                   └──< session_seats
   └──< identities                    身份绑定：微信 openid / 学号 / 设备号 → 学生

checkin_sessions ──< checkin_events    签到事件流（渠道、证据、幂等键）
classrooms ──< checkin_sessions        教室地理围栏（后加字段，兼容旧数据）
integration_outbox                     出箱：待推给 WPS / 微信的事件
settings / audit_log                   配置与审计
```

表职责与关键字段：

| 表 | 说明 | 关键列 |
| --- | --- | --- |
| `checkin_sessions` | 一场签到 | `date` 唯一、统计列由明细反算、`window_start/window_end` 签到时间窗、`classroom_id` |
| `attendance_records` | 明细（人 × 场） | `(session_id, student_id)` 唯一、`status` 五态 |
| `checkin_events` | 渠道事件流水 | `channel`、`idempotency_key` 唯一、`evidence` JSON、`result` |
| `identities` | 外部身份绑定 | `(channel, external_id)` 唯一 → `student_id` |
| `classrooms` | 教室与围栏 | `latitude/longitude/radius_m` |
| `api_clients` | 机器凭证 | `key_hash`（不存明文）、`scopes`、`revoked` |
| `integration_outbox` | 集成出箱 | `topic`、`payload`、`status`、`attempts` |

## 4.5 线程模型（为什么服务端不在 UI 线程）

```
GUI 线程                              HTTP 线程（app::ServerThread）
├─ MainWindow / 四个管理页             ├─ Database（独立连接，WAL）
├─ Database（控制台自己一条连接）      ├─ Repository / Services / Router
└─ ServiceController                   ├─ StaticFileServer / HttpServer
   startService() ──新建线程──────────►  └─ exec() 事件循环，处理全部请求
   stopService()  ──quit+wait─────────►
```

**这条约束是写死的**：HTTP 请求一律不在 GUI 线程执行。原因是一次真实的线上事故——
楼体 SVG 有 12 MB，浏览器打开登录页必然拉取它；单线程版本里这次读取 + 写 socket
占住 UI 线程超过 5 秒，Windows 判定 **AppHang** 并弹「程序未响应」，用户看到的就是"卡了"。
放到独立线程后同一次请求从 **5221 ms 降到 618 ms**，且界面全程可交互。

配套约定：

- 两个线程各有自己的 `Database` 连接（SQLite WAL 支持多连接读写），**不要跨线程共享 QSqlDatabase**；
- `LogHub` 是线程安全的（互斥量 + 文件追加），两个线程都可以写；
- `ServerRuntime` 用互斥量保护，跨线程通过信号（自动排队）通知界面刷新；
- 停止服务走 `quit() + wait(5000)`，**绝不 delete 正在处理连接的 QTcpServer**；
- 服务对象全部在 `ServerThread::run()` 内创建，线程结束时按声明逆序析构。

## 5. 扩展点（照着做就行）

### 5.1 新增一个 HTTP 接口

1. 在 `api/routes.h` 加一行 `void registerXxxRoutes(Router&, ApiContext&);`
2. 新建 `api/routes_xxx.cpp`，实现 `registerXxxRoutes`（照抄相邻文件的骨架）
3. 在 `api/router_registry.cpp` 的 `installApiRoutes()` 里调用它
4. 业务逻辑写进 `service/`，SQL 写进 `db/repository_*.cpp`
5. 补 `tests/release-smoke.ps1` 的断言

### 5.2 新增一个签到渠道（未来接微信 / WPS / 硬件闸机）

1. 在 `domain/checkin.h` 的 `CheckinChannel` 里加枚举值
2. 实现「渠道 → 学生」的身份解析（`identities` 表，`service/checkin_service` 已给出钩子）
3. 提供一个把原始消息转成 `CheckinRequest` 的适配器（微信是 `intent_parser`，WPS 是文档行映射）
4. **不要再写一条写库路径** —— 统一走 `CheckinService::submit()`，它负责幂等、策略、写明细、发事件

### 5.3 新增一张表

1. 往 `db/schema.cpp` 的建表列表追加 `CREATE TABLE IF NOT EXISTS`（必须可重复执行）
2. 需要默认值时在 `ensureDefaults()` 里 `INSERT OR IGNORE`
3. 不要写 `ALTER TABLE` 之外的历史迁移脚本：本项目用「全部 IF NOT EXISTS / OR IGNORE」保证幂等升级

## 6. 编码约定

- **一个文件一个聚合**，尽量 ≤ 400 行；超过就按「资源」或「页签」再拆。
- 每个 `.cpp` 顶部用 3~5 行注释说明「这个文件负责什么、被谁调用」。
- `service/` 的函数返回 `bool` + `QString *error`（与 `db/` 一致），错误文案即面向用户的中文。
- 跨层传递的结构体只用 `domain/models.h` 里的 POD，不在各层重复定义。
- 常量阈值集中在 `domain/attendance_rules.h`，不要在 SQL 或路由里散落魔法数字。
- 路由函数的顺序固定为：**鉴权 → 解析 → 校验 → 调 service → 审计 → 序列化**，便于横向比对。

## 7. 与桌面控制台的关系

`ui/` 直接使用 `service/` 与 `db/`，**不经过 HTTP**（同一进程内不需要序列化）。
所以新增业务能力时：先写 `service/`，再分别给 `api/` 和 `ui/` 各接一次——两者共用同一份规则。
