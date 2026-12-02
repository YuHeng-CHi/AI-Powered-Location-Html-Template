> **历史文档（演示版时期的并行开发约定）**：其中「文件归属」「演示账号」「本地 CSV 预览导入」等
> 约定在正式发布版中已经调整。当前版本的后台管理见 `README.md` 第 4/5 节，接口见 `docs/API.md`。

��网版 UI 契约（并行开发约定）

> 目标：登录页与主页 `index.html` 风格完全一致；PC 与手机端都可用；前后端并行开发不互相踩文件。
> 视觉基准：`web/src/css/style.css`（深海蓝主题 / 四时天空 / 61 号楼 / 液态玻璃 / 折角装饰）。

## 1. 文件归属（严格，不要越界写别人的文件）

| 归属 | 文件 |
| --- | --- |
| Lead | `online-version/web/src/css/style.css`（追加联网版通用样式）、`web/src/js/api.js`、`web/index.html` 之外的骨架文件 |
| 登录页 Agent | `web/login.html`、`web/src/css/login.css`、`web/src/js/login.js` |
| 主页 Agent | `web/index.html`、`web/src/js/app.js` |
| 后端 HTTP Agent | `server/http/http_server.h/.cpp`、`server/http/static_files.h/.cpp` |
| 后端数据 Agent | `server/db/**`、`server/auth/**`、`server/api/**` |

**禁止修改**：`style.css` 中已有的 `:root` 变量与既有规则（只允许读取）；`data.js` / `charts.js` / `sky.js`（可直接引用，不得改动）；后端不得动 `web/**`；前端不得动 `server/**`。

## 2. 复用资产（已就位）

- `web/src/css/building.css`（楼体背景样式：CSS 引用 `web/assets/building_corner.svg`；VTracer 矢量化 61 号楼写实图，3072×1024、宽高比 3:1、固定底部、无位图 PNG）
- `web/assets/campus-building.jpg`、`web/assets/campus-road.jpg`（拍立得照片）
- `web/src/css/style.css`：`:root` 设计变量、`.bg-scene` 四套天空、`#buildingImg`、`.hero`、`.sky-orb`、`.cloud`、`.star`、`.leaf-fall`、`.card`、`.btn`、`.chip`、`.reveal`、`body.night` 夜间玻璃、`#buildingImg` 背景层容器、`.wx-switch`
- `web/src/js/sky.js`：`window.WeatherFX.mount(canvasId)` → `{ setMode(mode), getMode() }`，mode ∈ `sunny|cloudy|rain|snow`；引擎会在 `#buildingImg` 内自动创建 `#roofFx` 楼体特效层（积雪/水花/冰凌，位于页面内容之下），`#weatherFx` 仅绘制空中的雨雪粒子
- `web/src/js/charts.js`、`data.js`：主页渲染用

## 3. 登录页（login.html）硬性要求

### 3.1 背景与氛围（必须与 index 一致）

`<body class="auth-page">`，骨架里的背景层 id/class 与 index **完全一致**，顺序一致：

```html
<div id="bgScenes" aria-hidden="true">
  <div class="bg-scene" data-wx="sunny"></div>
  <div class="bg-scene" data-wx="cloudy"></div>
  <div class="bg-scene" data-wx="rain"></div>
  <div class="bg-scene" data-wx="snow"></div>
</div>
<div id="buildingImg" class="building-scene" aria-hidden="true"></div>
<canvas id="weatherFx"></canvas>
```

- 顶部保留 hero 氛围元素：`#skyOrb`（class `sky-orb`）、三朵 `.cloud`、`#skyDecor`、时段问候语 `#greeting`。
- 保留右侧/顶部的天气切换 `#wxSwitch` 与玻璃切换 `#glassSwitch`，按钮 `data-wx` / `data-glass` 与 index 相同；玻璃主题持久化 local storage key 用 `glassThemeOverride`（与 index 相同，登录页切换后主页一致）。
- 脚本顺序：`src/js/sky.js` → `src/js/api.js` → `src/js/login.js`；样式：`src/css/style.css` → `src/css/online.css` → `src/css/login.css`。

### 3.2 登录卡片

- 液态玻璃卡片：背景/边框/阴影/圆角直接引用 style.css 的设计语言（可用 CSS 变量：`--card`、`--ink`、`--ink-2`、`--leaf`、`--ginkgo`、`--radius`、`--shadow`），暗色时随 `body.night` 切换。
- 卡片内容：品牌区（🪪 / 校徽式渐变图标 + "课堂签到小助手" + 副标题）、`<form id="loginForm">`、用户名输入（`autocomplete="username"`）、密码输入（`autocomplete="current-password"`）、密码可见切换按钮（`aria-label` 齐全）、"记住我"复选框、登录按钮、错误提示区（`role="alert"`、`aria-live="polite"`）、演示账号提示、页脚版本信息。
- 交互：
  - 提交时禁用按钮并显示"登录中…"加载态；回车可提交。
  - 失败显示接口返回的中文 `message`（网络异常时显示"无法连接服务器，请确认后端已启动"）。
  - 成功后 `location.replace("index.html")`（若 URL 有 `?next=` 且值为白名单 `index.html` 则跳该页）。
  - 已存在有效 token（`OV.api.getToken()` 且 `/api/auth/me` 返回 200）时自动跳转 `index.html`，避免重复登录。
  - 记住我：勾选时 token 存 localStorage；不勾选时存 sessionStorage（api.js 已封装，直接 `OV.api.login(username, password, remember)`）。
- 演示账号提示默认展示：`teacher / Class@2026`、`admin / Admin@2026`（来自后端种子数据；文案标注"演示环境"）。
- 无障碍：label 绑定 input、按钮可 Tab、焦点可见、错误有 aria、触控区域 ≥ 44px。

### 3.3 PC / 手机端布局

| 断点 | 布局 |
| --- | --- |
| < 720px | 单列：顶部 hero 气氛区（问候语 + 切换按钮），下方玻璃卡片上下居中，卡片 padding 20px；输入框 `font-size: 16px` 防 iOS 缩放；页面允许纵向滚动不横向滚动 |
| 720px–1024px | 单列加宽，卡片最大宽 420px，居中 |
| ≥ 1024px | 两栏：左侧品牌叙事（大标题、说明、2–3 个演示指标小玻璃块），右侧登录卡片；整体最大宽 1020px，垂直居中；楼体背景仍在底部 |

- 使用 `min-height: 100dvh` 方案兼容手机地址栏；`padding-bottom: env(safe-area-inset-bottom)`。
- 动画：入场用 style.css 的 `.reveal`（`--d` 变量错峰），禁用 `prefers-reduced-motion` 时不动画。

## 4. api.js 契约（Lead 提供，直接使用，不要改）

全局对象 `window.OV`：

```js
OV.api.getToken()                       // string | null（localStorage "ov.token" 优先，其次 sessionStorage）
OV.api.getUser()                        // 用户对象 | null（localStorage "ov.user" JSON）
OV.api.login(username, password, remember) // Promise<{token, user, expiresAt}>，失败 throw Error(message, status, code)
OV.api.logout()                         // Promise<void>，总是清理本地 token
OV.api.me()                             // Promise<user>，401 时 throw
OV.api.request(path, { method, body, auth }) // Promise<数据>；业务失败 throw ApiError
OV.api.requireAuth()                    // Promise<user>；未登录/失效 → location.replace("login.html?next=index.html")
OV.api.report()                         // Promise<report>（/api/report）
OV.api.redirectToLogin(next)            // 内部使用
OV.api.onUnauthorized(callback)         // 可选订阅 401
```

- 401 时主页必须跳登录（`requireAuth` 已内置）。
- token 存储 key：`ov.token`、`ov.user`；清除时两个都清。

## 5. 主页（index.html）改造要求

- **保留** 现有全部元素 id（`#greeting`、`#todayRate`、`#kpis`、`#seatmap`、`#rankBody`、`#btnExport`、`#fileImport`、`#btnReroll`、`#ioMsg`、`#wxSwitch`、`#glassSwitch` 等，app.js 依赖它们）。
- 移除 `custom_data.js` 引入（联网版数据来自 API），保留 `data.js` 作为接口失败时的本地演示兜底。
- `<script>` 顺序：`data.js` → `charts.js` → `sky.js` → `api.js` → `app.js`。
- 新增顶栏（放在 `header.hero` 内 `.hero-inner` 顶部）：品牌小标 + 当前用户信息（`avatar` 首字母 + `displayName` + 角色中文标签）+ 数据状态点 + 退出按钮 `#btnLogout`（点击 `OV.api.logout()` 后跳登录页）。使用 style.css 已追加的 `.topbar`、`.user-chip`、`.avatar`、`.btn-icon`、`.online-dot` 类。
- `app.js`：
  - `boot()` 改为 async：先 `const user = await OV.api.requireAuth()`（失败自动跳登录）；再 `const data = await OV.api.report()` 渲染；
  - 接口失败（非 401）：显示顶部 `.app-alert` 错误横幅（"无法连接服务器，已切换到本地演示数据"）并回退 `generateDataset(SEED)`，页面不得白屏；
  - `#btnReroll` 文案改为"刷新数据"，点击重新拉取 `/api/report` 渲染（不再随机种子；失败时保留原数据并提示）；
  - 导入 CSV 保留，但提示"仅本地预览，不会写入服务器"；导出 CSV 保持客户端导出；
  - `#todayChip`、页脚等文案可微调为联网语义（"服务端已同步"）。
- 顶部用户信息需在 `body.night` 下可读。
- 移动端不横向滚动；桌面 ≥ 720px 沿用原多列布局。

## 6. online.css 由 Lead 提供的通用类（可直接使用，勿修改该文件）

- 布局与登录态：`.topbar`、`.topbar-brand`（含 `.brand-mark`）、`.topbar-right`、`.user-chip`、`.avatar`、`.role-tag`、`.online-dot`（`.off` 为断开态）、`.btn-icon`、`.app-alert`（`.show` / `.err`）、`.loading-overlay`（`.hide`）、`.spinner`、`.toast`（`.show` / `.err`）、`.glass-panel`。
- 表单基础：`.ov-field`、`.ov-input`（`.has-toggle`）、`.ov-input-wrap`、`.ov-field-err`。
- 两个页面都必须引入 `src/css/online.css`（放在 style.css 之后、页面专属样式之前）。

## 7. 验收清单

- [ ] 登录页 PC/手机两种宽度均无横向滚动、无遮挡、无文字溢出。
- [ ] 登录页与主页天空、楼体背景、玻璃、按钮、字体风格一致（同一套 CSS 变量）。
- [ ] 用户名密码错误有中文错误提示；后端未启动有网络错误提示；加载态不重复提交。
- [ ] 登录成功进入主页，主页显示当前用户；退出后回到登录页；直接访问 index.html 无 token 时跳登录页。
- [ ] 天气/玻璃切换在登录页与主页均可使用且状态一致（localStorage）。
- [ ] 后端接口 401 时主页自动跳登录页。
- [ ] 浏览器控制台无 JS 报错。
