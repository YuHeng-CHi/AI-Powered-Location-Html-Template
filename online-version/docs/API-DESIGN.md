# 数据接口设计（面向 WPS / 微信 Bot / 地理位置）

> 本文是**契约**，不是现状清单。现状见 `docs/API.md`，分层见 `docs/ARCHITECTURE.md`。
> 目标：三项未来接入都**复用同一条签到写库路径**，不为每个渠道再造一套表或一套接口。

## 0. 一句话结论

把「谁、在哪一场、什么状态、凭什么、什么时候」抽象成一条 **签到事件（CheckinEvent）**，
所有渠道（人工 / WPS 文档 / 微信群 Bot / 地理围栏）都只是**不同的证据来源与身份解析方式**：

```
渠道适配器  ──►  CheckinRequest  ──►  CheckinService.submit()  ──►  考勤明细 + 事件流水 + 集成出箱
（微信/LLM、WPS、地理）      （渠道无关）        （幂等/策略/审计）
```

这样新增第四个渠道时，只需要写「适配器 + 身份解析」，**不碰表结构、不碰考勤规则、不碰前端**。

---

## 1. 通用约定

### 1.1 响应信封

沿用现有约定，成功与失败都是 JSON：

```json
{ "ok": true,  "...": "业务字段" }
{ "ok": false, "error": "<机器码>", "message": "<中文提示>", "details": { } }
```

新增错误码（与既有码并存）：

| HTTP | error | 含义 |
| --- | --- | --- |
| 400 | `invalid_checkin` | 签到请求字段不合法（渠道、状态、时间格式） |
| 401 | `invalid_api_key` | 机器凭证缺失 / 无效 / 已吊销 |
| 403 | `scope_denied` | 凭证或用户缺少该操作权限 |
| 409 | `duplicate_event` | 幂等键已存在（**同时返回首次事件的完整内容**） |
| 422 | `policy_rejected` | 通过校验但被业务策略拒绝（时间窗外 / 超出围栏 / 低精度） |
| 429 | `rate_limited` | 渠道限流（按人 / 按群 / 按集成账号） |
| 501 | `not_implemented` | 契约已定、实现待接（WPS OAuth、微信回调验签等） |

`policy_rejected` 与 `invalid_checkin` 的区别很重要：**前者要落一条被拒绝的事件**（便于审计与申诉），后者不落库。

### 1.2 三类调用主体

| 主体 | 凭据 | 用途 | scope 示例 |
| --- | --- | --- | --- |
| 人类用户 | `Authorization: Bearer <token>` | Web / 桌面 / 补签 | `admin`, `teacher` |
| 集成（机器） | `Authorization: Bearer <api_key>` 或 `X-Api-Key` | 微信 Bot、WPS 同步 | `checkin:write`, `report:read`, `wps:pull` |
| 签名回调 | `X-Signature` + `X-Timestamp` | 微信服务器 → 本服务 | （仅回调端点） |

机器凭证只存哈希（`api_clients.key_hash`），明文仅在创建时返回一次；可轮换、可吊销、可限 IP。

### 1.3 幂等

写接口接受可选请求头 `Idempotency-Key`（缺省时由服务端按规则合成）：

```
合成规则 = sha256( channel | sessionId | studentId | floor(occurredAt, 1min) )
```

- 重复提交返回 `200` + `duplicate: true` + 首次事件（**不重复改考勤**）；
- 同一人同一场、但 `occurredAt` 跨分钟 → 视为新事件，由策略层决定是否覆盖（见 2.4）。

### 1.4 分页

统一 `?limit=&offset=`，响应带 `total`；事件流额外支持游标 `?after=<sequence>`（与日志接口一致）。

---

## 2. 核心：统一签到模型

### 2.1 事件资源

```json
{
  "id": 1024,
  "channel": "geo",
  "sessionId": 30,
  "studentId": 12,
  "studentName": "齐桓",
  "status": "present",
  "occurredAt": "2026-12-01T07:52:10+08:00",
  "receivedAt": "2026-12-01T07:52:11+08:00",
  "confidence": 0.93,
  "idempotencyKey": "…",
  "result": "accepted",
  "reason": null,
  "evidence": { "distanceM": 38, "accuracyM": 12 }
}
```

`result` ∈ `accepted` | `rejected` | `duplicate`；`reason` 为拒绝原因码（`out_of_window`、`out_of_fence`、`low_accuracy`、`unknown_student`…）。

### 2.2 `POST /api/checkin`（渠道无关入口）

```http
POST /api/checkin
Authorization: Bearer <api_key 或用户 token>
Idempotency-Key: wx-msg-8f3a…
Content-Type: application/json

{
  "channel": "wechat",
  "target": {
    "sessionId": 30,
    "student": { "studentNo": "2024010101" }
    // 或 { "student": { "channelUserId": "oX9b…" } } 由 identities 表解析
    // 或 { "session": { "date": "2026-12-01", "course": "线性代数" } }
  },
  "status": "present",
  "occurredAt": "2026-12-01T07:52:10+08:00",
  "confidence": 0.93,
  "evidence": { "sourceMessageId": "8f3a…", "groupId": "…" }
}
```

成功：

```json
{ "ok": true, "duplicate": false,
  "event": { "id": 1024, "result": "accepted", "...": "..." },
  "attendance": { "studentId": 12, "status": "present" },
  "session": { "id": 30, "present": 26, "rate": 92.9 } }
```

**这是三项接入共用的唯一写入口。** 渠道适配器只负责组装这个 body。

### 2.3 `GET /api/checkin/events`（管理员）

```
?sessionId=30&channel=wechat&result=rejected&after=0&limit=100
```

返回事件流，用于核对「谁在群里发了什么、为什么没记上」。

### 2.4 冲突与覆盖策略（写在 `service/checkin_service`）

| 场景 | 行为 |
| --- | --- |
| 同一人同一场首次签到 | 写入，`result=accepted` |
| 重复事件（同幂等键） | `duplicate`，不改库 |
| 已存在 `present`，又收到 `leave` | **拒绝**（`downgrade_denied`），保留更强证据 |
| 已存在 `leave`，管理员改 `present` | 允许，`channel=manual`、`confidence=1.0` |
| 时间窗外（默认签到窗 ±0 / 可配） | 落事件 `rejected/out_of_window`，不改明细 |
| 地理围栏外 | 落事件 `rejected/out_of_fence`，不改明细（可配置为记 `late`） |

--force` 仅管理员可用，用于事后纠正。

---

## 3. 接入一：WPS 在线文档

### 3.1 定位

WPS 文档在本项目中承担两种角色，**接口分开**，不要混成一个「同步」按钮：

| 方向 | 场景 | 接口 | 谁发起 |
| --- | --- | --- | --- |
| 文档 → 系统（pull） | 老师在 WPS 表格维护名单 / 补录场次 | `POST /api/integrations/wps/import` | WPS 侧脚本 / 我们主动拉 |
| 系统 → 文档（push） | 系统把汇总写回 WPS 表格给老师看 | `GET /api/integrations/wps/export` + 出箱推送 | 我们 |

第一阶段只做**拉取式**：我们提供「规范化表格」接口，由 WPS 侧（或老师的手动操作）调用/粘贴，
服务端不长期持有 WPS OAuth 凭证，减少权限面。第二阶段再评估 OAuth 直连。

### 3.2 `POST /api/integrations/wps/import`

```json
{
  "documentId": "wps-doc-9f2a",
  "revision": 17,
  "kind": "sessions" | "students",
  "mode": "merge" | "replace",
  "onConflict": "update" | "skip" | "fail",
  "headers": ["日期", "课程", "应到", "实到", "迟到", "早退", "缺勤", "请假"],
  "rows": [ ["2026-12-01", "线性代数", "28", "26", "1", "0", "0", "1"] ]
}
```

响应：

```json
{ "ok": true, "inserted": 2, "updated": 0, "skipped": 0,
  "errors": [ { "row": 5, "code": "invalid_date", "message": "日期格式应为 yyyy-MM-dd" } ],
  "documentId": "wps-doc-9f2a", "revision": 17 }
```

要点：

- **表头驱动**：服务端按 `headers` 做字段映射，不依赖列顺序；中英文表头都认（沿用现有 `CsvHeaderMap`）。
- **行级错误不整体失败**：能导入的导入，`errors` 里逐行返回，老师改完再提交一次（幂等，靠 `(documentId, revision)` 去重）。
- `mode=replace` 会删除该 `documentId` 上一次导入但本次缺失的场次 —— 默认 `merge`，避免误删。
- 权限：`scope=wps:pull`；审计记录 `documentId/revision/影响行数`。

### 3.3 `GET /api/integrations/wps/export?since=2026-11-01&kind=report`

返回**可直接贴进表格**的结构（不是 CSV 文本，而是二维数组 + 表头），让 WPS 侧自行渲染：

```json
{ "ok": true, "generatedAt": "2026-12-01T10:00:00+08:00",
  "sheets": [
    { "name": "场次", "headers": ["日期", "课程", "实到", "出勤率"], "rows": [ … ] },
    { "name": "学生", "headers": ["学号", "姓名", "签到", "出勤率"], "rows": [ … ] }
  ] }
```

### 3.4 身份与安全

- 机器凭证 `scope=wps:pull`，绑定来源 IP 白名单（公司出口 IP）；
- 可选 HMAC 签名（与微信回调同一套 `X-Signature` 方案），用于跨公网调用。

---

## 4. 接入二：微信群 @Bot + 大模型

### 4.1 链路

```
① 群成员 @bot："到了 线性代数"
        ↓ 微信服务器回调
② POST /api/integrations/wechat/webhook      （验签 + 去重，5s 内必须 200）
        ↓ 归一化为 WechatMessage{msgId, groupId, openId, chatText, at}
③ service/intent_parser                       （规则优先，兜底大模型）
        ↓ CheckinIntent{action, status, sessionHint, confidence}
④ service/checkin_service.submit()            （与其它渠道完全同一条路径）
        ↓
⑤ integration_outbox                          （异步发回执，避免阻塞微信回调）
```

**关键：微信回调只做三件事** —— 验签、落库（消息原文 + msgId）、把处理结果塞进出箱。
任何 LLM 调用都不允许出现在回调的同步路径里（微信要求 5 秒内响应）。

### 4.2 `POST /api/integrations/wechat/webhook`

```http
POST /api/integrations/wechat/webhook
X-Timestamp: 1764550330
X-Nonce: 9f2a
X-Signature: <sha256(token + timestamp + nonce + body)>

{ "msgId": "wx-8f3a", "groupId": "g-1001", "openId": "oX9b…",
  "text": "@签到bot 到了 线性代数", "at": "2026-12-01T07:52:10+08:00", "msgType": "text" }
```

响应永远 `200 {ok:true}`（除非验签失败 → 401），真正结果走出箱回执。

### 4.3 大模型输出契约（**严格 JSON，白名单动作**）

```json
{
  "action": "checkin" | "leave" | "query" | "none",
  "confidence": 0.0,
  "session": { "date": "2026-12-01", "course": "线性代数" },
  "status": "present" | "late" | "leave" | "absent",
  "target": { "mode": "self" | "other", "name": "李冠葶" },
  "reason": "用户说『到了』，推断为到场签到"
}
```

硬约束（在 `service/intent_parser.cpp` 里强制，不信模型自觉）：

1. `action` 不在白名单 → 一律按 `none` 处理并回「没听懂」；
2. `confidence < 0.6` → 不落库，回澄清话术；
3. `target.mode=other` → 仅 `admin` 允许代签，其他人一律拒绝；
4. 模型**只输出意图**，绝不输出 SQL / 学生 ID / 状态改写的指令；
5. 时间缺省取「当前打开的场次」，没有打开场次则回「现在没有进行中的签到」。

### 4.4 身份与绑定

微信 `openId` 不等于学号，必须显式绑定（`identities` 表）：

```
1) 管理员在后台为某学生生成 6 位绑定码（有效期 10 分钟）
2) 学生在群里 @bot 发：绑定 123456
3) 服务端核销绑定码 → identities(channel=wechat, external_id=openId, student_id)
4) 之后所有消息按 openId 解析学生；未绑定 → 回「请先绑定学号」
```

### 4.5 群与场次的对应

`group_bindings`：`groupId → className/sessionId`。
未绑定的群 → 回「本群未绑定班级」。
场次优先取「当前时间落在签到窗内」的那一场；多场冲突时要求用户补一句课程名。

### 4.6 限流与幂等

| 维度 | 限制 |
| --- | --- |
| 每人 | 5 条 / 分钟 |
| 每群 | 60 条 / 分钟 |
| 幂等 | `msgId` 唯一索引；重复回调直接 200 不重复处理 |
| LLM 成本 | 规则命中（「到了」「请假」）不调模型；未命中才调，且带 3 秒超时 |

### 4.7 回执模板（出箱）

```
✅ 齐桓 2026-12-01 线性代数 已签到（到场）
⚠️ 没找到进行中的签到，请老师先开一场
❓ 你是想签到还是请假？回复「签到」或「请假」
```

---

## 5. 接入三：地理位置签到

### 5.1 数据

`classrooms`：`name / latitude / longitude / radius_m / accuracy_limit_m`。
`checkin_sessions.classroom_id` 指向教室；未配置教室的场次不接受地理签到（回 `not_configured`）。

### 5.2 `POST /api/checkin`（channel=geo）

```json
{ "channel": "geo",
  "target": { "sessionId": 30, "student": { "studentNo": "2024010101" } },
  "status": "present",
  "occurredAt": "2026-12-01T07:52:10+08:00",
  "evidence": { "latitude": 45.7521, "longitude": 126.6324,
                "accuracyM": 12, "source": "gps", "mock": false, "offline": false } }
```

### 5.3 判定规则（`domain/geo` + `service/checkin_service`）

| 检查 | 规则 | 拒绝码 |
| --- | --- | --- |
| 精度 | `accuracyM <= classroom.accuracy_limit_m`（默认 50） | `low_accuracy` |
| 距离 | Haversine(坐标, 教室) `<= radius_m + accuracyM` | `out_of_fence` |
| 时间窗 | `window_start <= occurredAt <= window_end` | `out_of_window` |
| 速度 | 与本人上一次事件距离/时间 > 200 km/h | `impossible_travel` |
| 伪造 | `evidence.mock=true` 或 `source` 不在白名单 | `untrusted_source` |
| 离线 | `offline=true` 时以 `occurredAt` 判窗，`receivedAt` 仅记录 | — |

### 5.4 隐私

- 坐标默认**只存距离与精度**，不存原始经纬度（`settings.geo.storeRaw=false` 默认）；
- 需要原始坐标时保留 4 位小数（约 11m）；
- 事件流对教师角色只展示「距离 38m」这类聚合值。

### 5.5 前端配合

浏览器 `navigator.geolocation` 精度通常 20–200m，教室里可能 >50m；因此：

- 提供「Wi-Fi 辅助」标志位（`evidence.source=wifi`，由教室 AP 的 BSSID 白名单判定，后续再接）；
- 允许老师把 `accuracy_limit_m` 调到 150m，并用 `status=late` 兜底。

---

## 6. 演进与兼容

1. **只增不改**：新能力一律新增端点 / 新增字段；既有 `/api/**` 语义不变（WebUI 依赖它们）。
2. **机器主体与用户主体分离**：机器凭证不继承任何人类角色，只按 `scopes` 授权。
3. **弃用流程**：在响应加 `Deprecation` + `Sunset` 头，并保留至少一个大版本。
4. **契约测试**：每个接入的 JSON 示例都应有对应的 `tests/` 断言（见 `tests/release-smoke.ps1`）。

## 7. 落地顺序建议

| 阶段 | 内容 | 依赖 |
| --- | --- | --- |
| P1（本次已铺好骨架） | `checkin_events` / `identities` / `api_clients` / `classrooms` 表；`POST /api/checkin`；规则型意图解析；地理围栏判定 | 无 |
| P2 | 微信回调验签 + 出箱回执 + 绑定码 | 公众号/企业微信资质 |
| P3 | 大模型意图解析（把 `LlmIntentParser` 换成 HTTP 实现） | 模型服务 + 预算 |
| P4 | WPS 文档拉取 / 回写 | WPS 开放平台应用 |
