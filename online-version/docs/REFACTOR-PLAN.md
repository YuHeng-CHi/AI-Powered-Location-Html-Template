# 项目重构方案（v1 · 基于 2026-12-02 代码盘点）

> 目标：① 滚动丝滑 ② 代码逻辑/注释整理 ③ UI 与实现分层 ④ 数据接口协议统一并留抽象位

---

## 一、现状盘点（实测）

### 后端 server/ 共 13 977 行

| 目录 | 行数 | 职责 | 评价 |
| --- | --- | --- | --- |
| api | 3874 | 路由+解析+鉴权 | 太厚，routes_checkin.cpp 单文件 1718 行 |
| db | 4072 | SQL 与仓储 | 分层清楚 |
| ui | 4181 | Qt 界面 | main_window.cpp 1453 行 |
| http | 1266 | 自研 HTTP 服务器 | 良好 |
| service | 1072 | 业务用例 | 良好 |
| core | 590 | 基础设施（日志/配置） | 良好 |
| domain | 436 | 模型与规则 | 模型/规则混放 |
| auth | 346 | 鉴权 | 良好 |
| app | 182 | 启动装配 | 良好 |

共 84 个 API 路由。

### 前端 web/ 共 6 900 行

| 文件 | 行数 | 问题 |
| --- | --- | --- |
| admin.js | 1714 | 一个文件含 5 个页面的渲染+事件+请求 |
| app.js | 811 | 报告页渲染+图表调度+主题耦合 |
| sky.js | 591 | 整屏 canvas 动画，滚动时占满合成器 |
| login.js | 484 | 登录+欢迎页 |
| charts.js | 360 | Canvas 图表 |
| api.js | 185 | 唯一网络层，可作为拆分基础 |

---

## 二、问题清单

### P1 滚动卡顿（本次已修）
整屏 canvas 每帧重绘，滚动时抢合成器预算；已在滚动期间暂停动画，滚停 180ms 恢复。

### P2 代码组织
api/ 里混入业务逻辑（WPS 解析、暂存归档、CSV 导入都在路由文件）；前端无模块边界；注释风格不统一。

### P3 分层不彻底
后端 api/ 直接调用 repository 跳过 service；前端 DOM、状态、请求、渲染混在同一函数。

### P4 接口协议不统一
响应格式三套（{ok:true,...} / 裸数据 / {error:{...}}）；错误码英文与中文 message 混用；分页只有 limit 无 total；时间格式有的 ISO 有的本地。

---

## 三、目标结构

### 3.1 后端（收敛，不推倒重来）

~~~
server/
  app/        启动装配、依赖注入
  http/       协议层（Request/Response/Router/静态文件）
  api/        只做解析+鉴权+调用 service+序列化
  service/    业务用例
  domain/     模型 models.h + 规则 rules/
  db/         仓储实现
  ports/      ★抽象接口
  adapters/   ★外部集成实现
~~~

新增抽象（server/ports/）：

| 接口 | 用途 | 现有实现 |
| --- | --- | --- |
| IFormProvider | 外部表单来源（字段解析、事件类型） | WPS |
| ICheckinChannel | 签到来源通道 | 已有 channel 枚举 |
| IRepository | 数据访问 | SQLite Repository |
| ITunnel | 公网隧道 | cpolar CLI |

### 3.2 前端（ES Module 拆分，无需打包工具）

~~~
web/src/js/
  core/
    api.js      网络封装 + 统一协议解包
    dom.js      $ / $$ / esc / 事件委托
    format.js   日期/数字/状态标签
  features/
    report/     原 app.js
    admin/      原 admin.js（dashboard/records/students/wps 再拆）
    auth/       原 login.js
    sky/        原 sky.js
    charts/     原 charts.js
  entries/      main-report.js / main-admin.js / main-login.js
~~~

样式同理拆 tokens.css / base.css / components.css / pages/*.css。

### 3.3 统一 API 协议

成功响应：

~~~json
{ "ok": true, "data": {}, "error": null, "requestId": "req_..." }
~~~

失败响应：

~~~json
{ "ok": false, "data": null,
  "error": { "code": "INVALID_TOKEN", "message": "回调令牌不匹配" },
  "requestId": "req_..." }
~~~

错误码枚举集中在 server/core/error_codes.h，前端 core/error-codes.js 同步：

~~~
AUTH_INVALID_CREDENTIALS  AUTH_TOKEN_EXPIRED  AUTH_FORBIDDEN
VALIDATION_INVALID_FIELD  VALIDATION_MISSING_FIELD
NOT_FOUND_RESOURCE        CONFLICT_DUPLICATE
CHECKIN_REJECTED_WINDOW   CHECKIN_REJECTED_DUPLICATE
INTEGRATION_INVALID_TOKEN INTERNAL_ERROR
~~~

分页统一为 page/pageSize，返回 items/page/pageSize/total。
时间统一 ISO-8601（UTC 存储，前端按 Asia/Shanghai 展示）。
兼容策略：老接口先加 data 字段不改结构，前端 api.js 内部解包，全切后再删旧格式。

---

## 四、实施顺序（每步可独立验收）

| 阶段 | 内容 | 风险 | 验收 |
| --- | --- | --- | --- |
| S0（已完成） | 滚动性能修复 | 低 | 手感 + 无掉帧 |
| S1 | 抽 ports/ 抽象 + error_codes，路由不直接调仓储 | 中 | 冒烟 101 项 |
| S2 | 前端拆 core/ + features/ + entries | 中 | 三页 CDP 加载 + 两套测试 |
| S3 | API 包络统一（渐进） | 中 | 老前端不崩 |
| S4 | routes_checkin.cpp 拆三文件；main_window.cpp 拆页面类 | 中 | 构建 + Qt 截图 |
| S5 | 注释与命名统一 | 低 | 人工抽查 |

---

## 五、S0 已落地

1. sky.js 滚动期间暂停 canvas 动画（滚停 180ms 恢复）
2. style.css 增加 overscroll-behavior-y: none 与 fixed 图层合成提示
3. 入场动画 0.6s → 0.32s，位移 18px → 12px

> S1~S5 按表逐步执行，每阶段跑冒烟 + 审核测试后再合入。

---

## 六、实施进度（滚动更新）

| 阶段 | 内容 | 状态 | 说明 |
| --- | --- | --- | --- |
| S0 | 滚动性能 | 已完成 | 滚动暂停天空动画 + 合成提示 |
| S1 | ports 抽象 / 错误码 | 已完成 | `core/error_codes.h`、`ports/i_form_provider.h`、`ports/i_attendance_repository.h` |
| S2 | 前端 core/entries 结构 | 已完成 | `core/{dom,format,http}.js` + 三页单入口（admin.html 已修正为真正走模块） |
| S3 | API 包络统一 | 已完成 | 全部业务接口 `{ok,data,error}`；登录/注册因 Set-Cookie 保留平铺；测试与脚本已适配 |
| S4 | 大文件拆分 | 已完成 | 后端 `routes_checkin.cpp` 1718 → 220（+rooms 457 / wps 652 / helpers）；前端 `admin.js` 1714 → 1496（弹窗与工具并入 `features/admin/util.js`） |
| S5 | 注释与命名统一 | 已完成 | 后端 103 个文件补齐「职责/接口/约定」文件头（routes 自动列端点）；前端 7 个模块补职责头 |

### 已知例外与后续

- 登录/注册保持平铺响应（需在同一响应上挂 Set-Cookie）。
- `admin.js` 仍承载 10 个视图的业务逻辑，后续可按视图继续拆到 `features/admin/*.js`。
- 前端页面约定：全局库（charts/sky）用经典脚本，页面逻辑一律 ES Module 单入口。
