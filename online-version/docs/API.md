# 正式发布版 API 契约（v2.2）

> 与 v1（演示版）的差异：新增后台管理、数据导入导出、日志、数据库浏览、审计接口；
> 登录页不再暴露演示账号；报告数据不再有前端兜底副本。

所有 JSON 为 UTF-8；时间使用 ISO-8601（`+08:00`）；默认监听 `0.0.0.0:8080`。

## 1. 通用约定

### 1.1 认证

服务端接受两种凭据，优先级：`Authorization: Bearer` → `ov_session` Cookie。

- 人类浏览器：登录/注册时下发 `Set-Cookie: ov_session=<token>; Path=/; HttpOnly; SameSite=Lax; Max-Age=…`，
  之后打开页面无需再登录；
- 脚本 / 机器：继续用 `Authorization: Bearer <token 或 ov_ 开头的 API Key>`；
- 注销会同时撤销 token 并清除 Cookie。

- 登录成功返回 64 位十六进制 Token；服务端 `auth_tokens` 表保存，7 天（记住我）/ 12 小时（否则）过期。
- 受保护接口需带 `Authorization: Bearer <token>`。
- 401 响应：`{ "ok": false, "error": "unauthorized", "message": "登录已失效，请重新登录" }`。
- 权限：`role=admin` 才能访问 `/api/admin/**`，其他角色返回 403 `forbidden`。

### 1.2 错误响应

```json
{ "ok": false, "error": "<机器码>", "message": "<中文提示>" }
```

| HTTP | error | 场景 |
| --- | --- | --- |
| 400 | `bad_request` | JSON 解析失败、字段缺失、业务校验不通过 |
| 401 | `invalid_credentials` / `unauthorized` / `invalid_password` | 账号密码错误 / Token 无效 / 原密码错误 |
| 403 | `forbidden` | 角色不足 |
| 404 | `not_found` | 资源或接口不存在 |
| 405 | `method_not_allowed` | 路径存在但方法不允许 |
| 409 | `conflict` | 唯一约束冲突、删除最后一个管理员等 |
| 413 | `payload_too_large` | 请求体超过 8 MiB |
| 429 | `too_many_attempts` | 登录失败过多（60 秒内 5 次） |
| 500 | `internal_error` | 服务器内部错误（不泄露堆栈） |

### 1.3 用户对象

```json
{ "id": 1, "username": "admin", "displayName": "管理员", "role": "admin", "lastLoginAt": "2026-12-01T10:31:59+08:00" }
```

`role` ∈ `admin` | `student`（v2.2 起移除 teacher）。
用户对象另含 `studentId`（0 表示未绑定学生）。

## 2. 公共接口

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/api/health` | `{ok,service,version,time,uptimeSeconds,data:{...}}`（双形状） |
| POST | `/api/auth/login` | `{username,password,remember}` → `{token,expiresAt,user}`，并下发 `ov_session` Cookie |
| POST | `/api/auth/register` | 学生自助注册：`{username,password,studentNo,displayName?,inviteCode?}`，成功即登录 |

## 3. 登录态接口（任意角色）

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/api/auth/students` | 公开：返回**尚未绑定账号**的学生（注册页下拉用） |
| GET | `/api/auth/me` | 当前用户（Bearer 或 `ov_session` Cookie 均可） |
| POST | `/api/auth/logout` | 撤销 Token（幂等） |
| POST | `/api/auth/password` | `{oldPassword,newPassword}`，成功后该用户全部 Token 失效 |
| GET | `/api/report` | 前台主数据（见下） |
| GET | `/api/report/sessions?limit=N` | 场次列表，`limit` 默认 30，上限 500 |
| GET | `/api/report/sessions/:id` | 单场明细：`{session, leaveNames, specials:[{name,note}], timeLabel}`（报告页「查看场次」用） |
| GET | `/api/report/students?limit=N` | 学生列表，`limit` 默认 200，上限 500 |
| GET | `/api/export/sessions.csv` | 场次 CSV |
| GET | `/api/export/students.csv` | 学生 CSV |
| GET | `/api/export/report.csv` | 汇总 CSV（场次块 + 学生块） |

### 3.1 `GET /api/report` 结构

```json
{
  "meta": { "className": "早八线代班", "term": "2026 秋季学期", "teacher": "王老师",
            "period": "2026-10-19 ~ 2026-11-27", "totalSessions": 30, "totalStudents": 28,
            "generatedAt": "2026-12-01T10:31:59+08:00", "version": "2.0.0" },
  "sessions": [ { "id": 30, "date": "11/27", "dateIso": "2026-11-27", "course": "线性代数",
                  "total": 28, "present": 25, "late": 0, "early": 0, "absent": 0, "leave": 3,
                  "rate": 89.3, "avgTime": "07:52", "weekday": 4, "realtime": true } ],
  "students": [ { "id": 28, "studentNo": "2024010128", "name": "李冠葶", "checkins": 29,
                  "late": 1, "rate": 96.7, "streak": 12, "status": "ok", "onLeave": true } ],
  "latest": { "session": {},
              "seats": [ { "name": "孙政语", "col": 3, "row": 1, "note": null } ],
              "leaveNames": ["齐桓"],
              "specialNames": ["迟钰恒"],
              "specials": [ { "name": "迟钰恒", "note": "我爱蔡徐坤" } ],
              "rows": 6, "cols": ["左侧","中左","中右","右侧"],
              "timeLabel": "早八 · 08:00 接龙" }
}
```

约束：`present+late+early+absent+leave = total`；`rate = present/total*100`（1 位小数）；
`status` 规则 `>=90 ok` / `65~90 warn` / `<65 bad`；`sessions` 按日期升序，`students` 按签到次数降序。

## 4. 后台管理接口（`role=admin`）

### 4.1 概览

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/api/admin/overview` | `{overview, service, settings, me}`，见下 |

`overview`：`students/sessions/attendanceRecords/users/activeTokens/auditEntries/latestSession/dbPath/dbSize/className/term`
`service`：`listening/host/port/uptimeSeconds/requests/errors/version/webRoot/dbPath/logDir/startedAt`

### 4.2 学生

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/api/admin/students?q=` | 列表（按学号升序，`q` 匹配姓名或学号） |
| POST | `/api/admin/students` | `{studentNo,name}` |
| PATCH | `/api/admin/students/:id` | `{studentNo?,name?}` |
| DELETE | `/api/admin/students/:id` | 级联删除该生考勤与座位 |

### 4.3 场次与考勤

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/api/admin/sessions?limit&offset` | 按日期倒序分页，返回 `total` |
| POST | `/api/admin/sessions` | `{date,course,avgTime}`，按当前名单初始化全勤 |
| PATCH | `/api/admin/sessions/:id` | `{date?,course?,avgTime?,realtime?}`（统计字段由明细重算） |
| DELETE | `/api/admin/sessions/:id` | 级联删除考勤与座位 |
| GET | `/api/admin/sessions/:id/attendance` | `{session, records:[{studentId,studentNo,name,status}]}` |
| PUT | `/api/admin/sessions/:id/attendance` | `{records:[{studentId,status}]}`，事务写入并重算统计 |
| GET | `/api/admin/sessions/:id/seats` | `{seats,rows,cols}` |
| PUT | `/api/admin/sessions/:id/seats` | `{seats:[{studentId,col,row,note}]}`，整场替换 |

`status` ∈ `present|late|early|absent|leave`。

### 4.4 用户

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/api/admin/users` | 列表（不含密码字段） |
| POST | `/api/admin/users` | `{username,displayName,role,password}`，密码 ≥ 8 位 |
| PATCH | `/api/admin/users/:id` | `{displayName?,role?}`，禁止把最后一个管理员降级 |
| POST | `/api/admin/users/:id/password` | `{password}`，重置并强制下线 |
| DELETE | `/api/admin/users/:id` | 禁止删除自己 / 最后一个管理员 |

### 4.5 日志与审计

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/api/admin/logs?after=&limit=&level=` | 增量日志；`after` 为上次的 `lastSequence` |
| GET | `/api/admin/audit?limit&offset` | 操作审计倒序分页 |

`level` ∈ `debug|info|warn|error`；日志项：`{sequence,time,level,category,message}`。

### 4.6 数据库可视化

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/api/admin/db/tables` | 表清单 + 每张表的列定义与行数 |
| GET | `/api/admin/db/tables/:name?limit&offset` | 结构 + 数据行（分页，`password_hash` 脱敏为 `***`） |
| POST | `/api/admin/db/query` | `{sql,limit}`，仅允许 `SELECT/WITH/PRAGMA/EXPLAIN` |

### 4.7 设置 / 导入导出 / 维护

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/api/admin/settings` | 全部设置项 |
| PUT | `/api/admin/settings` | `{key:value,...}`（值必须为字符串） |
| POST | `/api/admin/import/students` | `{csv}` 或 `{rows:[{studentNo,name}]}`，按学号 upsert |
| POST | `/api/admin/import/sessions` | `{csv}` 或 `{rows:[...]}`，按日期 upsert 并按统计重排明细 |
| GET | `/api/admin/export/attendance.csv?sessionId=` | 单场考勤明细 |
| GET | `/api/admin/export/users.csv` | 后台用户 |
| GET | `/api/admin/export/audit.csv` | 操作审计 |
| POST | `/api/admin/backup` | `VACUUM INTO` 备份到 `data/backups/` |
| POST | `/api/admin/maintenance/purge-tokens` | 清理过期 Token |

CSV 表头（导入时中英文均可）：

```
学生：学号,姓名
场次：日期,课程,应到,实到,迟到,早退,缺勤,请假[,平均时间]
```

## 5. 静态资源

| 路径 | 说明 |
| --- | --- |
| `/` | 302 → `/login.html` |
| `/login.html` / `/index.html` / `/admin.html` | 页面 |
| `/src/**`、`/assets/**` | 静态文件（正确 MIME、`no-store`） |

安全头：`X-Content-Type-Options: nosniff`、`X-Frame-Options: DENY`、`Referrer-Policy: no-referrer`；
目录穿越（`..`、`%2e%2e`、反斜杠）一律 403/404。

## 响应包络（协议 v2）

新接口统一返回下面的结构（旧接口暂时保持平铺字段，迁移期两者并存）：

```json
{ "ok": true,  "data": { },  "error": null }
{ "ok": false, "data": null, "error": { "code": "INVALID_TOKEN", "message": "..." } }
```

- 错误码统一取自 `server/core/error_codes.h`，前端 `web/src/js/core/format.js` 只做展示。
- 成功判断只看 `ok`；不要依赖 HTTP 状态码以外的字段。
- `/api/health` 已改为**双形状**：同时保留 `service/version/time/uptimeSeconds` 平铺字段与 `data` 包络，供旧脚本平滑过渡。

**登录/注册也已统一**：`data` 里带 `token/expiresAt/user`，同时 `Set-Cookie` 仍挂在同一响应上（前端 `api.js` 会自动摊平，页面代码照旧读 `token/user`）。

迁移顺序：新接口直接写 `api::ok()` / `api::fail()`；旧接口逐个补 `data` 字段，前端 `web/src/js/api.js` 负责兼容两种形状。
