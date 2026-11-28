# 联网版 API 契约（v1）

> 本文件是前后端并行开发的唯一契约来源。后端必须按此实现，前端必须按此消费。
> 所有 JSON 均为 UTF-8；时间使用 ISO-8601（带 +08:00 时区）；服务器默认监听 `0.0.0.0:8080`。

## 1. 通用约定

### 1.1 认证方式

- 登录成功返回一次性随机 token（服务端仅保存 token 本身，7 天过期）。
- 受保护接口必须携带请求头：`Authorization: Bearer <token>`。
- token 失效 / 缺失 / 过期时返回 `401`，响应体：
  ```json
  { "ok": false, "error": "unauthorized", "message": "登录已失效，请重新登录" }
  ```
- 公开接口：`GET /api/health`、`POST /api/auth/login`，以及全部静态资源。

### 1.2 错误响应格式

除 200 外，统一为：

```json
{ "ok": false, "error": "<机器可读错误码>", "message": "<面向用户的中文提示>" }
```

| HTTP | error 码 | 使用场景 |
| --- | --- | --- |
| 400 | `bad_request` | JSON 解析失败、字段缺失、参数非法 |
| 401 | `invalid_credentials` | 用户名或密码错误 |
| 401 | `unauthorized` | token 缺失 / 无效 / 过期 |
| 404 | `not_found` | 接口不存在 |
| 405 | `method_not_allowed` | 路径存在但方法不允许 |
| 429 | `too_many_attempts` | 短时间内登录失败过多（可选实现） |
| 500 | `internal_error` | 服务器内部错误（不泄露堆栈） |

响应必须带 `Content-Type: application/json; charset=utf-8` 与 `Cache-Control: no-store`。

### 1.3 用户对象

```json
{
  "id": 1,
  "username": "teacher",
  "displayName": "王老师",
  "role": "teacher",
  "lastLoginAt": "2026-11-27T23:30:00+08:00"
}
```

`role` 取值：`admin` | `teacher` | `student`。

## 2. 接口清单

### 2.1 GET /api/health（公开）

```json
{ "ok": true, "service": "class-checkin-online", "version": "1.0.0", "time": "2026-11-27T23:30:00+08:00" }
```

### 2.2 POST /api/auth/login（公开）

请求：

```json
{ "username": "teacher", "password": "Class@2026", "remember": true }
```

- `username` 与 `password` 必填，去除首尾空白；长度 1–64 / 1–128。
- `remember`：true 时 token 有效期 7 天，false 时 12 小时（可选，默认 7 天）。

成功 `200`：

```json
{
  "ok": true,
  "token": "64-hex-characters",
  "expiresAt": "2026-12-04T23:30:00+08:00",
  "user": { "id": 1, "username": "teacher", "displayName": "王老师", "role": "teacher", "lastLoginAt": "2026-11-27T23:30:00+08:00" }
}
```

失败：`401 invalid_credentials`（用户名不存在与密码错误使用同一提示，防用户枚举）。

### 2.3 GET /api/auth/me（鉴权）

```json
{ "ok": true, "user": { "...": "用户对象" } }
```

### 2.4 POST /api/auth/logout（鉴权）

撤销当前 token，成功返回 `{ "ok": true }`；token 无效也返回 200（幂等）。

### 2.5 GET /api/report（鉴权）★ 前端主数据

返回对象与离线模板 `src/js/data.js` 的 `generateDataset()` 结构完全一致，前端 `app.js` 可直接复用渲染逻辑：

```json
{
  "meta": {
    "className": "早八线代班",
    "teacher": "王老师",
    "period": "10/19 ~ 11/27",
    "totalSessions": 30,
    "totalStudents": 28,
    "generatedAt": "2026-11-27T23:30:00+08:00"
  },
  "sessions": [
    {
      "id": 30, "date": "11/27", "course": "线性代数",
      "total": 28, "present": 25, "late": 0, "early": 0, "absent": 0, "leave": 3,
      "rate": 89.3, "weekday": 4, "avgTime": "07:52", "realtime": true
    }
  ],
  "students": [
    {
      "id": 28, "studentNo": "2024010128", "name": "李冠葶",
      "checkins": 29, "late": 1, "rate": 96.7, "streak": 12,
      "status": "ok", "onLeave": true
    }
  ],
  "latest": {
    "session": { "...": "与 sessions 最后一场相同" },
    "seats": [ { "name": "孙政语", "col": 3, "row": 1, "note": null } ],
    "leaveNames": ["齐桓", "张璨", "李冠葶"],
    "rows": 6,
    "cols": ["左侧", "中左", "中右", "右侧"],
    "timeLabel": "早八 · 08:00 接龙"
  }
}
```

字段约束（必须由 SQL 聚合得出，不能硬编码整个 JSON）：

- `sessions` 按日期升序；`rate = present / total * 100`，保留 1 位小数；`present + late + early + absent + leave = total`。
- `students` 按签到次数降序（同次数按学号升序）；`checkins` 为该生 `present/late/early` 记录数；`rate = checkins / totalSessions * 100`；`status` 规则：`rate >= 90 → ok`、`65 <= rate < 90 → warn`、`rate < 65 → bad`；`onLeave` 表示最近一场为请假。
- `latest.session` = 最后一场；`latest.seats` 仅包含该场到场的座位记录；`rows` 固定 6，`cols` 固定四列。
- `meta.generatedAt` 为服务器当前时间。

### 2.6 GET /api/report/sessions?limit=N（鉴权）

`limit` 默认 30，最大 200。返回：

```json
{ "ok": true, "total": 30, "sessions": [ { "...": "同上 sessions 元素" } ] }
```

### 2.7 GET /api/report/students?limit=N（鉴权）

`limit` 默认 28，最大 200。返回：

```json
{ "ok": true, "total": 28, "students": [ { "...": "同上 students 元素" } ] }
```

## 3. 静态资源

| 路径 | 说明 |
| --- | --- |
| `/` | 302 重定向到 `/login.html` |
| `/login.html` | 登录页（是否已登录由前端判断） |
| `/index.html` | 报告主页（前端会检查 token，无 token 跳登录） |
| `/src/...` `/assets/...` | 静态文件 |

要求：

- `GET` 与 `HEAD` 支持；`POST` 等对静态路径返回 405。
- 正确 MIME（html/css/js/json/png/jpg/svg/ico/csv/woff2）。
- 防目录穿越：拒绝任何规范化后逃逸 web 根目录的路径（`..`、编码 `%2e%2e`、反斜杠均需处理后判断），返回 403 或 404。
- 静态响应头：`Cache-Control: no-store`、`X-Content-Type-Options: nosniff`、`X-Frame-Options: DENY`、`Referrer-Policy: no-referrer`。
- 不存在的文件返回 404 文本页。

## 4. 安全要求（后端）

- 密码存储：PBKDF2-HMAC-SHA256，随机 16 字节 salt，迭代 120000，输出 32 字节，十六进制存储；比较使用常量时间比较。
- SQL：全部使用 `QSqlQuery::prepare` + `addBindValue`（或安全占位符），禁止字符串拼接用户输入。
- token：`QRandomGenerator::system()` 生成 32 字节 → 64 位十六进制；服务端 `auth_tokens` 表保存；登录成功更新 `users.last_login_at`。
- 请求体上限 1 MB；超限返回 413。
- 日志不得输出密码、token 原文。
