# C++ 后端写法笔记

> 读者：会一点 C++ / Qt，想看懂「一个能上线的后端该怎么组织」。
> 这份笔记讲**为什么这么写**（取舍与踩过的坑），`docs/ARCHITECTURE.md` 讲**有哪些东西**（地图）。
> 全部例子都来自本项目（Qt6 + SQLite + 手写 HTTP，单进程二进制）。

---

## 0. 一页速览：8 个关键决定

| 决定 | 本项目做法 | 换来的好处 | 付出的代价 |
| --- | --- | --- | --- |
| 分层 | `http → api → service → db`，`domain` 谁都不依赖 | 改 SQL 不碰协议，改协议不碰业务 | 多写一层转发函数 |
| 持久化 | 不用 ORM，SQL 全部集中在 `Repository` | SQL 可控、可读、可索引优化 | 手写映射代码 |
| 错误 | 不抛异常跨层：结果对象 / `bool + QString *error` | 调用方必须处理失败 | 每层都要传 error 指针 |
| 装配 | 显式依赖注入（`Services` / `ApiContext`） | 可测试、无隐藏全局状态 | 装配处要手写构造顺序 |
| 并发 | 单进程双线程，**每线程一条 SQLite 连接** | UI 不被慢请求拖死 | 跨线程只能过数据库 |
| 一致性 | 幂等键 + 可重放 + 出箱（outbox） | 弱网重试、重复推送都安全 | 需要设计键与归属标记 |
| 传输 | 手写 HTTP/1.1（Qt6 没有 `QHttpServer`） | 限流、头、CSP 全在自己手里 | 要自己处理分片、超时、413 |
| 安全 | 默认逐项关死（PBKDF2、HttpOnly、限流、白名单） | 校园网暴露也不至于出事 | 代码量增加 |

---

## 1. 分层：用「依赖方向」代替设计模式

一句话判据（Code Review 时按这条卡）：

> **SQL 只在 `db/`，阈值与策略只在 `domain/` 与 `service/`，`api/` 只做三件事：解析、鉴权、序列化。**

```
web/ ─► http/ ─► api/ ─► service/ ─► db/
                          │
                          └─► domain/（纯数据与规则，零 I/O）
```

好处不是「好看」，而是**改动的爆炸半径可预测**：

- 换数据库/改索引 → 只动 `db/`；
- 改接口字段 → 只动 `api/` + 前端；
- 改业务阈值（时间窗、围栏、出勤率口径）→ 只动 `domain/`。

可以当自检命令用：

```bash
grep -r "QSqlQuery" server/api server/service    # 应该为空
grep -r "HttpResponse" server/db server/domain   # 应该为空
```

`domain/models.h` 里全是 POD 结构体，几乎没有成员函数。这不是强迫症：**纯数据层可以随便拷贝、随便传，跨线程也安全**。

---

## 2. 一个请求的真实旅程

以「保存考勤」为例：

```
PUT /api/admin/sessions/30/attendance
  │
  ├─ http/http_server.cpp   HttpConnection 状态机
  │     读字节 → 找到 CRLFCRLF → 解析请求头 → 校验 Content-Length
  │     → 限流（IP + 桶）→ 路由 dispatch
  ├─ http/router.cpp        /api/admin/sessions/:id/attendance → pathParams{id=30}
  ├─ api/routes_admin_data.cpp
  │     resolveCaller()      Bearer → ApiCaller（用户或机器凭证）
  │     requireAdmin()       不够权限直接 403（响应已填好）
  │     parseJsonObject()    失败直接 400
  │     → context.checkin->submit(...)
  ├─ service/checkin_service.cpp   幂等 / 策略 / 写库 / 事件 / 出箱
  ├─ db/repository_*.cpp           只跑 SQL
  └─ api 序列化                    { ok:true, data:{...} }
```

几个值得注意的实现细节：

**① 一个连接只处理一个请求，然后关掉。** 没有 keep-alive，省掉了一整类状态机 bug（管线化、半关闭、粘包）。校园流量这个量级完全够用。

**② 头解析分两段。** 先等空行，拿到 `Content-Length` 再等 body；超时用 `QTimer` 兜底（慢速攻击不会永久占连接）。超限直接 413。

**③ handler 是无状态函数**：`HttpResponse handler(const HttpRequest&)`。所有依赖从 `ApiContext` 拿，路由表只是 `std::function` 的列表。想加鉴权/日志，改分发处一处即可。

**④ 为什么手写 HTTP？** Qt6 本环境没有 `QHttpServer` 模块。手写的代价是几百行，收益是限流、响应头（CSP / nosniff）、路径穿越防护全在自己手里，且不引入第三方依赖（部署就是一个 exe）。

---

## 3. 装配与依赖注入：`Services` + `ApiContext`

新手最容易写成「到处 new + 全局单例」。这里用的是两步显式装配：

```cpp
// app/services.cpp
Services::Services(Database &database, Repository &repository)
    : m_integrations(std::make_unique<IntegrationService>(repository))
    , m_checkin(std::make_unique<CheckinService>(repository, *m_integrations))
    , m_report(std::make_unique<ReportService>(database, repository))
    , m_staging(std::make_unique<StagingService>(repository, *m_checkin))
{
    m_sessions = std::make_shared<auth::SessionManager>(database);
    rebind(database, repository);
}
```

- **构造顺序就是依赖顺序**（Integration → Checkin → Staging），编译器帮你检查；
- `SessionManager` 用 `shared_ptr`，因为路由 lambda 也要持有它；
- `rebind()` 是为桌面控制台准备的：关库再开库时指针整体换一遍，不用重建整个应用。

`ApiContext` 是「一次请求能看到的全部依赖」：

```cpp
struct ApiContext {
    Database *database = nullptr;
    Repository *repository = nullptr;
    ReportService *report = nullptr;
    CheckinService *checkin = nullptr;
    IntegrationService *integrations = nullptr;
    StagingService *staging = nullptr;
    std::shared_ptr<auth::SessionManager> sessions;
};
```

于是所有路由都长这样，新增一个服务只改 `ApiContext` + 装配处，**不用动几十个 handler 的签名**：

```cpp
router.add("GET", "/api/report", [ctx](const HttpRequest &r) -> HttpResponse {
    ...
});
```

规则：**能用引用就用引用；只有「可能为空 / 会被替换」才用指针**。本项目只有两个真正的全局单例——日志总线 `LogHub` 和运行态 `ServerRuntime`，因为它们要被 `qInfo()` 这种无参调用场景碰到。

---

## 4. 错误处理：不抛异常跨层

C++ 后端最大的分歧点。本项目选「结果对象」，原因三条：

1. 这些错误**都是业务结果**，不是程序 bug：学生迟到、重复签到、权限不够、参数不合法；
2. 异常跨层 catch 很容易写漏（Qt 事件循环 / 信号槽里更难追踪）；
3. 每条失败都要变成**中文提示 + 错误码**给前端，塞进异常很别扭。

三种「错误语言」各管一段：

| 层 | 表达方式 | 例子 |
| --- | --- | --- |
| domain / service | 结果对象 | `checkin::Result{Outcome::Rejected, reason, message}` |
| db / repository | `bool` + `QString *error`（出参） | `if (!setAttendance(..., &error)) return false;` |
| api | `HttpResponse` | `badRequest("学号不能为空")` |

关键区分——**「被拒绝」不是「服务器出错」**：

```cpp
struct Result {
    Outcome outcome = Outcome::Rejected;   // Accepted / Rejected / Duplicate
    QString reason;                        // 机器码：out_of_window / unknown_student ...
    QString message;                       // 给用户看的中文
    CheckinEventRow event;                 // 拒绝也留痕
};
```

API 层据此分流：`Rejected` → 422（带 `reason`），`Duplicate` → 200 + `duplicate:true`，只有真正的写库失败才是 500。**前端可以靠 `reason` 做分支，不用解析中文。**

守卫模式也值得抄：失败时**顺手把响应填好**，调用方一行结束：

```cpp
if (!requireAdmin(caller, &error)) return error;
```

错误码集中在 `core/error_codes.h`；前端目前只是把 `code` 原样透传给 `ApiError`（还没有同名对照表，想加就是一份 20 行的常量文件）——真要加的话走「后端 → 前端 → 文档」三步，避免两边各写一套字符串。

---

## 5. 数据访问：一个 Repository，按聚合拆文件

`repository.h` 只有声明，按业务分组（学生 / 场次 / 考勤 / 用户 / 设置 / 审计…）。实现拆成 `repository_students.cpp`、`repository_attendance.cpp`……每个文件一个业务域。

为什么不是一个超大 .cpp？因为**「声明即目录」**：看头文件就知道系统能做什么，点进去就是对应 SQL。共享工具放 `repository_detail.h`（`detail::setError`、`readSession`、`validStatuses`…）。

三条硬规则，违反一条就会出事：

**① 参数一律绑定，绝不拼字符串**

```cpp
query.prepare("UPDATE attendance_records SET note = ? WHERE session_id = ? AND student_id = ?");
query.addBindValue(note);
query.addBindValue(sessionId);
query.addBindValue(studentId);
```

**② 动态表名 / 列名先过白名单，再 quote**

数据库浏览器要拼表名：先查 `sqlite_master` 确认存在，再用 `quoteIdentifier()` 包起来——而不是把用户输入直接拼进 `prepare`。

**③ 事务成对出现，失败必 rollback**

```cpp
if (!database.transaction()) { setError(error, "无法开启事务"); return false; }
...
if (!query.exec()) { database.rollback(); return false; }
if (!database.commit()) { database.rollback(); return false; }
```

**行映射**用「列顺序常量 + 一个函数」：

```cpp
const char *kSessionColumns = "date, course, total, present, ...";
SessionRow readSession(const QSqlQuery &query);   // query.value(0..N)
```

代价是改列顺序必须同步改 `readSession`；所以列清单只写一处，所有查询都 `SELECT " + kSessionColumns`。

**统计不变量**：`attendance_records` 是事实，`checkin_sessions` 的 `present/late/rate` 是投影。**每次写明细后重算**（`recomputeSession`），而不是在业务里手改计数。任何渠道（网页 / WPS / 控制台 / 脚本）写进来的数据都不会让统计漂移。

**幂等键靠数据库约束兜底**：

```sql
CREATE UNIQUE INDEX IF NOT EXISTS idx_events_idem
    ON checkin_events(idempotency_key) WHERE idempotency_key <> '';
```

注意 `WHERE`：SQLite 的部分索引让「人工补签（无键）」可以有多条，而「带键的签到」全局唯一。

---

## 6. 并发：单进程、双线程、每线程一条连接

```
GUI 线程                              HTTP 线程（app::ServerThread）
├─ MainWindow / 各页面                 ├─ Database（自己的连接，WAL）
├─ ServiceController                   ├─ Repository + Services
└─ 直接调用 service / db               └─ Router + HttpServer + 归档定时器
```

为什么必须分线程：一张 12 MB 的楼体 SVG 或一次 CSV 导出，在 UI 线程里就是几秒卡死 → Windows 判 AppHang → 进程被结束。所以 `ServerThread::run()` 里**所有对象都在线程内创建、线程内销毁**：

```cpp
void ServerThread::run()
{
    Database database;                 // 线程私有
    Repository repository(database);
    Services services(database, repository);
    Router router;
    installApiRoutes(router, services.context());
    HttpServer server(&router, &staticFiles);
    ...
    exec();                            // 本线程事件循环
    database.close();
}
```

三条纪律：

1. **Qt 的 `QSqlDatabase` 不能跨线程用**（连接有线程亲和性）。两个线程各自 `Database::open`，靠 WAL 并发；
2. 写少读多 → `journal_mode=WAL` + `busy_timeout`，读不会被写卡住；
3. 线程之间**只通过数据库和 Qt 信号**通信（`LogHub::entryAdded` 用 `Qt::QueuedConnection` 投递到 UI），绝不共享裸指针。

定时任务（空闲自动归档）也跑在服务线程。

---

## 7. 幂等与一致性：最值得抄的一段

签到这种业务，**重复请求是常态**：手机弱网重发、WPS 同一条答卷推两次、老师连点两下。

### 7.1 幂等键：让「第二次」变成「同一条」

```cpp
// v1|渠道|场次|学生|分钟 → SHA-256
const QString raw = QStringLiteral("v1|%1|%2|%3|%4")
    .arg(channelName(channel)).arg(sessionId).arg(studentId)
    .arg(occurredAt.toSecsSinceEpoch() / 60);
```

带 `v1|` 前缀是为了**将来换算法不误判**：新旧键永不相撞。

### 7.2 冲突处理：键被占了怎么办

三种情况必须分开（**这里踩过坑**）：

- 键存在、同人同场、且是 accepted → 返回 `Duplicate`；
- 键存在、但是 **rejected** → **不能复用这个键**，换 `-r1`、`-r2`… 重试。否则「先被时间窗拒过一次」的学生永远补录不进来；
- 键存在、但是别人 / 别场 → 视为碰撞，换候选键并打警告日志。

### 7.3 归属标记：怎么知道「这条考勤是谁写的」

WPS 归档用的键是 `wps-stage-<id>`，于是「这条考勤是不是我这条答卷写的」变成一次前缀比较：

```cpp
const QString key = m_repository.latestAcceptedCheckinKeyFor(sessionId, studentId, error);
if (key.isEmpty()) return false;
return !key.startsWith(QStringLiteral("wps-stage-%1").arg(stagingId));
```

这条规则同时解决两个真实 bug：① 已归档答卷换学生后，旧学生的考勤要撤销；② **只撤销自己写的**，老师手工补签 / 地理签到写的绝不动。

### 7.4 出箱（Outbox）：不要在业务事务里调外部服务

```cpp
// 业务里只做一件事：把「要通知谁」写进表
m_integrations.enqueue(IntegrationService::topicAttendanceChanged(), payload, &error);
// 失败只记日志，绝不影响签到本身
```

好处：WPS 回调可以立刻 200 返回；外部服务挂了也不影响签到；worker 之后可以重放。

### 7.5 结论

> **跨服务不要大事务，用「幂等 + 可重试 + 出箱」换一致性。**

本项目没有把「写考勤」和「更新暂存状态」包进一个大事务（它们隔着 service 边界）。代价是可能中途失败，收益是层次干净；补偿手段是**归档可重放**：中断后重试会命中 `Duplicate`，然后正常把记录标记为已归档。

---

## 8. 安全：把「默认不安全」的地方逐个关掉

| 面 | 做法 |
| --- | --- |
| 口令 | PBKDF2-HMAC-SHA256、16 字节随机盐、24 万次迭代、**常量时间比较**；`iterations` 存在用户行里，登录成功自动升级老哈希 |
| 会话 | 32 字节随机 token；`HttpOnly` Cookie + `Bearer` 双通道；改密撤销该用户全部 token |
| 机器凭证 | `ov_` 前缀，库里只存 SHA-256（`key_hash`），可绑 IP、可吊销 |
| 限流 | 「客户端 IP + 桶」滑动窗口；**只信可信代理的 X-Forwarded-For**（直连一律用 socket 对端地址） |
| 静态文件 | URL 解码后判 `..`；再用 `canonicalFilePath()` 校验仍在 root 下 |
| 响应头 | `X-Content-Type-Options: nosniff`、`X-Frame-Options: DENY`、`Referrer-Policy`、CSP（脚本仅同源） |
| SQL | 绑定参数 + 标识符白名单 |
| 日志 | 不打印 token / 密码；请求日志只记路径（不记 query，避免 token 泄漏） |

诚实地说，还有一处可以更好：**`auth_tokens.token` 目前是明文存库**（对比 `api_clients.key_hash`）。改进方式是存 SHA-256、登录时按哈希查——改动面很小，是个很好的练习。

---

## 9. 可测试性：为「能脚本化验证」而设计

后端能不能测，一半在设计时就决定了：

- **`--headless` 一条命令起服务**，不依赖 GUI；`--db` / `--web-root` / `--port` 让测试用临时库、临时端口，绝不碰生产数据；
- **时间有统一入口** `auth::appNow()`（固定 Asia/Shanghai），要造假时间只改一处；
- **黑盒断言**：只用 HTTP + 「只读 SQL 核对」，不 mock 内部对象——重构实现不会大面积改测试；
- 现有脚本：`tests/release-smoke.ps1`（108 项接口 / 权限 / 导入导出）、`tests/wps-fixes-check.ps1`（33 项业务边界 + 限流）、`tests/ui-regression.mjs`（浏览器真跑）；
- 脚本支持 `-Exe` 参数后，可以**先验证候选构建再替换**（这次就是这样避开「文件被占用、链接失败」的坑）。

写这类脚本的经验：**每个用例都能独立复现**（临时库每次重建），失败时打印「实际值」而不只是 FAIL。

---

## 10. 照着做：三个常见扩展

### 10.1 新增一个接口（6 步）

1. `docs/API.md` 先写契约（方法、路径、请求、响应、错误码）；
2. `api/routes_*.cpp` 里加 handler：`resolveCaller` → 守卫 → `parseJsonObject`；
3. 业务逻辑写进 `service/`（不要写 SQL）；
4. 需要的 SQL 加到 `db/repository_*.cpp`（先声明在 `repository.h`）；
5. 用 `ok(payload)` / `badRequest(...)` 返回；
6. 在 `tests/release-smoke.ps1` 里补一条断言。

骨架：

```cpp
router.add("POST", "/api/admin/xxx/:id/do", [ctx](const HttpRequest &r) -> HttpResponse {
    const ApiCaller caller = resolveCaller(*ctx, r);
    HttpResponse error;
    if (!requireAdmin(caller, &error)) return error;
    QJsonObject body;
    if (!parseJsonObject(r, &body, &error)) return error;
    const qint64 id = parseIdParam(r);
    if (id < 0) return badRequest("id 无效");

    QString dbError;
    if (!ctx.repository->doSomething(id, &dbError)) return internalError(dbError);
    return ok({{"id", QJsonValue(id)}});
});
```

### 10.2 新增一个签到渠道（4 步）

1. `domain/checkin.h` 的 `Channel` 加枚举值（名字映射在 `checkin.cpp`）；
2. 把渠道原始报文归一化成 `checkin::Request`（学号 / 身份 / 状态 / 证据 / 幂等键）；
3. 调 `checkin.submit()`——**不要另开写库路径**，否则策略和幂等会分叉；
4. 需要异步回执就走 `IntegrationService::enqueue`。

### 10.3 新增一张表（5 步）

1. `db/schema.cpp` 的语句数组里加 `CREATE TABLE IF NOT EXISTS`（可重复执行）；
2. 老库兼容：`PRAGMA table_info` 检查 + `ALTER TABLE ADD COLUMN`（项目里就是这么加 `form_id` 的）；
3. `domain/models.h` 加 Row 结构体；
4. `repository.h` 声明 + `repository_<域>.cpp` 实现（列清单常量 + `readXxx`）；
5. 要对外暴露就加 `api/serialize.*` 的 `toJson`。

### 10.4 新增一个桌面页（Qt）

`ui/page_*.cpp` 一屏一个文件：继承 `QWidget`，实现 `setRepository()` + `refresh()`；想支持自动刷新再加 `refreshLive()`（先查库比对，数据没变不重建，避免打断用户输入）——参考 `page_students.cpp`。

---

## 11. 值得抄 / 要避开

**值得抄的 10 条**

1. SQL 唯一出口，声明即目录；
2. 结果对象表达业务失败，异常只留给 bug；
3. 守卫函数「顺手填响应」，调用方一行；
4. 幂等键带版本前缀 + 冲突换候选键；
5. 用键前缀做「归属标记」（谁写的这条数据）；
6. 统计由明细反算，不手改计数；
7. 出箱代替同步调用外部服务；
8. 每线程一条数据库连接 + WAL；
9. 临时库 + 临时端口的黑盒回归脚本；
10. 文档写「为什么」，代码写「是什么」。

**要避开的 5 个坑（本项目真实踩过）**

| 坑 | 后果 | 教训 |
| --- | --- | --- |
| 失败也标记「已处理」 | 记录从待办列表消失，没人知道失败了 | **只有成功或确认重复才改状态** |
| 直接信任 `X-Forwarded-For` | 客户端伪造头绕过限流 | 转发头只在**可信代理**后才采信 |
| 备注只进「事件证据」没进明细 | 控制台 / 网页备注列永远空 | 一个字段要有**唯一的落库路径**，别只存日志 |
| `QString` 默认是 null，绑进 NOT NULL 列变 NULL | 插入失败，报错还很难懂 | 统一 `nonNull()` / `COALESCE(?, '')` |
| 程序文件被占用还去链接 | `LNK1104`，容易误判「代码没生效」 | 先停进程，或先构建到临时目录验证 |

---

## 12. 阅读顺序（8 个文件，约 2 小时）

1. `server/domain/models.h` + `server/domain/checkin.h` —— 数据长什么样、签到契约是什么；
2. `server/db/repository.h` —— 只读声明，看系统能力清单；
3. `server/db/repository_attendance.cpp` —— 最短的完整 CRUD + 事务 + 重算；
4. `server/service/checkin_service.cpp` —— 业务编排、幂等、策略、事件（**最值得反复读**）；
5. `server/api/routes_admin_data.cpp` —— 一个标准 CRUD 路由的写法；
6. `server/http/http_server.cpp` —— 传输层：解析、限流、静态文件回退；
7. `server/app/services.cpp` + `server/main.cpp` —— 装配与两种入口；
8. `server/app/server_thread.cpp` —— 线程模型与定时任务。

读完再回头看 `docs/ARCHITECTURE.md`，那张分层图「每一条线都能落到具体文件」。

---

## 附：写法速查

| 场景 | 本项目写法 |
| --- | --- |
| 可能失败的操作 | `bool f(..., QString *error)`，失败时写中文原因 |
| 业务拒绝 vs 系统错误 | 结果对象（`Outcome`）vs `internalError()` |
| 空值 | `QString` 默认 null，入库前 `nonNull()` |
| 事务 | `transaction()` / `commit()` / `rollback()`，提前 return 前必 rollback |
| 唯一性 | 数据库唯一索引兜底（含部分索引） |
| 时间 | `auth::appNow()` + `toIsoString()`（统一 +08:00） |
| 日志 | `qInfo().noquote()`，token / 密码 / query 显式避开 |
| 新增依赖 | 写进 `ApiContext` + `Services::rebind`，不要加全局单例 |
