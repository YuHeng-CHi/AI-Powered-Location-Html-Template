# 课堂签到小助手 · 正式发布版

校园课堂签到汇总系统（联网版）。Qt6 + C++17 + SQLite 单文件后端，配套 Web 前台、Web 后台管理与 Qt6 桌面控制台。

> 版本 **2.2.0** · 数据全部存放在本机 `data/attendance.db`，不出校园。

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

### 2.4 账号模型（v2.2）

只有两种角色：**管理员（admin）** 和 **学生（student）**，不再有 teacher。

| 账号 | 来源 | 能做什么 |
| --- | --- | --- |
| `admin` | 首次建库自动创建 | 前台报告 + 后台全部管理功能 |
| 学生账号 | **登录页自助注册**，注册时选择自己的学号完成绑定 | 只能看自己的报告 |

- **注册即绑定**：一个学生只能绑定一个账号（服务端强约束，重复绑定返回 409）；
- **注册即登录**：注册成功直接进主页，并写入 HttpOnly Cookie；
- **免登录**：会话同时下发 `Set-Cookie: ov_session=…; HttpOnly; SameSite=Lax`，
  下次打开页面不用再登录（脚本/机器仍可用 `Authorization: Bearer`）；
- **邀请码可选**：管理员在「系统设置」加 `class.inviteCode` 后，注册必须填邀请码；
- **忘记密码**：`attendance_server.exe --reset-admin-password`（随机生成并打印），
  或 `--reset-admin-password --password 你的新密码`。

> 登录页不显示任何默认口令。首次部署后请立刻用上面的命令重置管理员密码。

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

### 数据自动刷新（v2.3）

控制台每 **3 秒**把**当前可见页**刷成库里的最新状态，网页 / 手机 / WPS 推送写进来的数据
（新学生、新场次、考勤变化、暂存池条数、账号最近登录）不用再手动点刷新：

- 只刷新当前页，不浪费 SQL；切到哪一页就先刷哪一页；
- 内容没变就什么都不做，变了才重建表格——**选中行与滚动位置保持不变**；
- 不覆盖正在输入的内容：考勤页有未保存的状态/备注时只更新提示（元信息会写「自动刷新已暂停」），
  WPS 表单正在改名或选定向时不重建行，设置页只在进入时同步一次；
- 状态栏右下角显示「已更新 HH:mm:ss」，点 **⟳ 自动刷新** 可随时暂停；
- 「暂存池」窗口自带 3 秒自动刷新（可取消勾选），「流入考勤」等子窗口打开时自动暂停。

命令行参数：

```
--headless, -n        无界面模式
--host, -H <addr>     监听地址（默认读 data/config.json，缺省 0.0.0.0）
--port, -p <port>     监听端口（默认 8080）
--db, -d <path>       SQLite 路径
--web-root, -w <dir>  前端静态目录
--tab, -t <page>      控制台启动时打开的页（侧边导航）
                      overview|sessions|attendance|wps|students|users|database|logs|settings
                      （也可以传旧版数字 1-7，按旧页签顺序换算）
```

---

## 5.5 静态资源与加载性能（v2.2）

> **原则：不改样式，只优化传输。**
> 早期版本曾把楼体矢量图换成 WebP 位图、把照片降分辨率——视觉上有损失，已全部回滚。

### 现状：资源保持原样

| 资源 | 体积 | 说明 |
| --- | --- | --- |
| `web/assets/building_corner.svg` | 11.87 MB | 楼体矢量背景，**保持原样** |
| `web/assets/campus-road.jpg` | 405 KB | 校园照片，原始分辨率 |
| `web/assets/campus-building.jpg` | 528 KB | 校园照片，原始分辨率 |
| `assets-src/opt/*.webp` | 合计 ~0.4 MB | 之前生成的位图，**已不引用**，仅留档备选 |

### 真正的优化：传输层

| 手段 | 效果 | 视觉影响 |
| --- | --- | --- |
| `deflate` 压缩文本类资源 | SVG **11.87 MB → 3.71 MB** | 无（矢量原样） |
| `ETag` + 304 | 二次访问不重复下载 | 无 |
| `Cache-Control: max-age=604800` | `/src` `/assets` 缓存 7 天 | 无 |

### 实测（Fast 3G / 205 KB/s，Edge + CDP 限速）

| 指标 | 结果 | 含义 |
| --- | --- | --- |
| DOMContentLoaded | **0.58 s** | 页面结构就绪，可以开始操作 |
| loadEvent | 22.2 s | 楼体背景图下载完成（装饰图，不挡操作） |
| 总下载 | 3.83 MB | 压缩后的 SVG + 页面本身 |

要点：12 MB 的楼体图是 **CSS 背景**，不参与首屏阻塞。
页面 0.58 秒就能用，背景慢慢刷出来；在千兆/校园网里基本无感。

### 如果以后想换回轻量版

`assets-src/opt/` 里留着 `building-2048.webp`（177 KB）、`building-1280.webp`（49 KB）
以及两张照片的 WebP。把 `web/src/css/building.css` 里的一行改回去、再把文件拷回 `web/assets/` 即可，
但要注意：**位图在超大屏上会比矢量糊**，这属于改变样式，需你确认后再做。
## 5.6 站点模式：审核期只开放个人空间

备案/上架审核时，网站不能是「未备案就先上线的应用」形态。本项目内置 **审核模式**：
打开后对外**只有一页个人空间**，登录页、后台页、前端脚本、业务图片全部 404。

| 请求 | `app`（完整应用） | `review`（审核模式） |
| --- | --- | --- |
| `/` | 302 → `/login.html` | 302 → `/space/` |
| `/space/` | 200（可访问） | **200**（唯一对外页面） |
| `/login.html` `/index.html` `/admin.html` | 200 | **404** |
| `/src/**` `/assets/**` | 200 | **404** |
| `/api/**` | 全部可用 | **除 `/api/health` 外全部 404** |

这不是「页面上不放链接」的软隐藏，而是**取不到文件**的硬隔离——
所以不可能从站点里翻出任何注册/登录/学生信息。

**接口也一并关掉**：`/api/auth/register` 本身就是注册接口，页面藏得住、接口藏不住。
审核模式下除 `/api/health` 外所有 API 返回 404。桌面控制台直接读 SQLite，不依赖 HTTP API，
所以关掉不影响管理端使用。

### 怎么切换

三种方式，任选一种（改完重启服务生效）：

1. **桌面控制台 → 设置 → 站点模式**，下拉选择 `完整应用 · app` / `审核模式 · 只开个人空间`；
2. 改 `data/config.json`：`"siteMode": "review"` 或 `"app"`；
3. 命令行临时覆盖：`attendance_server.exe --headless --site-mode review`。

> 优先级：命令行 > config.json > 默认 `app`。

### 审核页内容怎么改

页面在 `web/space/`，无 JS、无外部依赖，只有三个文件要动：

| 文件 | 改什么 |
| --- | --- |
| `web/space/index.html` | `<title>` 与 `<h1>` 里的名字、`.lede` 一句话、`.about` 自我介绍 |
| `web/space/style.css` | 配色与排版（默认暖白 + 黑字，刻意与产品界面的青绿风格区分开） |
| `web/space/img/*.webp` | 照片，同名覆盖即可（当前 3 张：林荫道、教学楼、屋檐） |

页脚已预留备案号位置（HTML 注释），号码下来后取消注释填上即可。

### 验收

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests\review-mode-check.ps1 -Port 8190
```

该脚本会启动一个 review 模式的实例，逐条断言：根路径重定向到 `/space/`、
四个应用页面全部 404、HTML 里不含「注册/登录/学生/签到/密码/账号」等字样、
照片可加载、API 仍可用。

### 通过后怎么切回

设置页选回 `完整应用 · app`（或把 `siteMode` 改成 `app`）并重启服务即可。
`web/space/` 留着不影响，`app` 模式下它只是一张额外的静态页。

---
## 5.7 长期运行（审核期常驻）

审核期间网站要一直在线，所以除了 `siteMode=review`，还装了一个**常驻守护**：
进程挂了会自动拉起，登录 Windows 后自动启动，不需要人工干预。

### 当前实际状态

| 项目 | 值 |
| --- | --- |
| 站点 | **在学习的鱼**（`web/space/`） |
| 监听 | `0.0.0.0:80`（80 端口，备案审核走的就是这个） |
| 模式 | `review`：只开放 `/space/`，其余页面与接口全部 404 |
| 自启 | 启动文件夹 VBS（计划任务被本机策略拒绝，非管理员装不了） |
| 保活 | `scripts/review-site.ps1` 守护循环，进程退出即重启 |
| 启动日志 | `logs/review-site.log` |

### 文件

| 文件 | 作用 |
| --- | --- |
| `scripts/review-site.ps1` | 守护循环：起服务、等退出、退避、再起 |
| `scripts/install-review-task.ps1` | 安装自启（先试计划任务，无权限则写启动文件夹） |
| `scripts/review-site-stop.ps1` | 停止守护与服务 |

### 常用命令

```powershell
# 看是否在跑
Get-Process attendance_server
Get-NetTCPConnection -LocalPort 80 -State Listen

# 看守护日志（每次启停都有记录）
Get-Content logs\review-site.log -Tail 20

# 停掉（审核结束/需要维护时）
powershell -ExecutionPolicy Bypass -File scripts\review-site-stop.ps1

# 重新装自启
powershell -ExecutionPolicy Bypass -File scripts\install-review-task.ps1

# 彻底卸载自启
powershell -ExecutionPolicy Bypass -File scripts\install-review-task.ps1 -Uninstall
```

### 两个必须知道的限制

1. **重启电脑后需要登录 Windows 才会自动启动**。启动文件夹靠「用户登录」触发；
   要开机即启动（不登录也跑），必须以管理员身份把触发器换成计划任务：
   ```powershell
   # 管理员 PowerShell 里执行
   $a = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument '-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File "D:\AAA_Datas\Projects\AI-Powered-Location-Html-Template\online-version\scripts\review-site.ps1"'
   $t = New-ScheduledTaskTrigger -AtStartup
   Register-ScheduledTask -TaskName 'ZaiXueXiDeYu-ReviewSite' -Action $a -Trigger $t -RunLevel Highest -User 'SYSTEM' -Force
   ```
2. **外网访问还需要两步**，这两步在本机做不到：
   - 把域名（如 `zaixuexidexiaoq.cn`）的 A 记录指向你家的**公网 IP**；
   - 在路由器上把外网 **80 端口**转发到本机 `192.168.8.54:80`。

   本机防火墙三个配置文件当前都是**关闭**状态，所以 80 端口不会被本机挡；
   内网已验证 `http://192.168.8.54/` 返回 200。

### 审核通过后怎么切回

```powershell
# 1. 停掉常驻
powershell -ExecutionPolicy Bypass -File scripts\review-site-stop.ps1
# 2. 切回完整应用（端口也建议改回 8080，80 留给正式站点）
#    改 data/config.json："siteMode": "app", "port": 8080
# 3. 用桌面控制台启动，或
.\build\attendance_server.exe --headless --site-mode app
```

---
## 5.8 运行档位：本地测试 / 公网审核

控制台顶部有个「模式」下拉，一键切换两种完全不同的运行形态：

| 档位 | 监听 | 站点模式 | 用途 |
| --- | --- | --- | --- |
| **本地测试 · 签到网站** | `127.0.0.1:8080` | `app` | 自己测试完整签到应用，只有本机能访问 |
| **公网审核 · 个人空间** | `0.0.0.0:80` | `review` | 对外只给个人空间，给备案审核用 |

**两档可以同时运行**：端口不同（80 / 8080），互不干扰。
典型场景就是现在这样——80 上跑着审核站，8080 上自己测签到应用。

档位会自动填好地址、端口、站点模式，避免出现「公网审核却开着登录页」这类错配。

### 日常操作（推荐流程）

1. 双击 **启动.bat** → 只打开控制台，**不会自动启动服务**；
2. 顶部「模式」选 `本地测试 · 签到网站`；
3. 点 **▶ 一键启动服务**；
4. 点 **打开浏览器** → `http://127.0.0.1:8080/login.html`；
5. 用管理员账号登录即可测试签到、场次、考勤、导出等全部功能。

> 启动.bat 之所以不再自动起服务：`data/config.json` 里的 `autoStartService` 已设为 `false`。
> 想恢复「打开控制台就自动起服务」，把它改回 `true` 即可。

### 审核站与测试站的关系

- **审核站（80）** 由 `scripts/review-site.ps1` 常驻守护独立托管，**地址 `0.0.0.0`、端口 `80`、模式 `review` 三项全部钉死**，
  所以控制台怎么改 `config.json` 都影响不到它（不会缩回回环地址、也不会被换成登录页）；
- **测试站（8080）** 由控制台管理，随时可启停；
- 两个进程共用同一个 `data/attendance.db`（SQLite WAL 支持多进程并发）。

### 常见情况

| 现象 | 原因 / 处理 |
| --- | --- |
| 点启动失败，提示 80 端口被占用 | 审核站已经在跑了，这是常驻守护的进程。测试请切到「本地测试」用 8080 |
| 8080 打不开 | 服务没启动。控制台点「一键启动服务」，或看 `logs/` |
| 想停审核站 | `powershell -ExecutionPolicy Bypass -File scripts\stop-review.ps1` |

---
## 5.9 域名与部署现状（2026-12-02 核查）

> 结论先说：**域名还在解析，而且指向的不是这台 Windows 机器。**

| 检查项 | 结果 |
| --- | --- |
| `zaixuexidexiaoq.cn` 的 A 记录 | `124.223.208.123`（腾讯云，Ubuntu + nginx 1.24.0） |
| 用公共 DNS（223.5.5.5 / 8.8.8.8）复核 | 同样返回该 IP，不是本地缓存 |
| `www.zaixuexidexiaoq.cn` | 无 A 记录 |
| 该 IP 的 `/` 与 `/space/` | 都返回 **404**（nginx 默认页） |

由此得出：

- 审核方若按**域名**访问，看到的是那台云服务器的 404，不是本机的个人空间；
- 本机 80 端口只对局域网可见（`http://192.168.8.54/`），与域名无关；
- 万一解析确实已关，也要等 TTL（约 10 分钟）过后再复核，别被缓存误导。

### 云服务器部署包

`deploy/space-site/` 是可直接上传的纯静态站点（无需任何运行时）：

```
deploy/space-site/
  index.html                        个人空间首页
  style.css
  img/*.webp                        3 张照片
  nginx-zaixuexidexiaoq.cn.conf     nginx 站点配置
  README.md                         上传三步走
```

另有打包好的 `deploy/zaixuexidexiaoq-site.zip`（约 258 KB），直接 scp 上去解开即可。
页面里的资源引用已改为**相对路径**，既能挂在 `/space/` 下，也能直接当站点根目录用。

---
## 5.10 控制台窗口与命令行（v2.2.1）

### 乱码已修

Windows 控制台默认是 GBK（936），程序输出是 UTF-8，所以以前会看到「鍛 y 埗鑒鋸…」。
现在程序启动时会把控制台代码页切到 **65001**：

```cpp
SetConsoleOutputCP(CP_UTF8);
SetConsoleCP(CP_UTF8);
```

三种入口都做了（headless / GUI / `--reset-admin-password`），实测附加到进程读到的 `outputCP=65001`。

### 黑框默认隐藏

| 启动方式 | 控制台窗口 |
| --- | --- |
| 双击 `启动.bat` | 黑框只闪不到 1 秒（脚本跑完就 `exit`，不再停 2 秒） |
| 双击 `启动-无窗口.vbs` | **完全没有黑框**（wscript 本身没有控制台，连那一下闪都没有） |
| 双击 `attendance_server.exe` | **不显示**（控制台独占 → 自己藏起来） |
| 从 cmd / 终端里运行 exe | 保留（没带参数时不藏，避免把你自己的终端藏掉） |
| `启动-无界面.bat` | 保留（服务器模式需要看日志） |
| `启动-调试.bat` | 保留（传 `--keep-console`，排错用） |

三种策略，优先级从高到低：

```cpp
if (cmd.keepConsole)        { /* 什么都不做：窗口留着 */ }
else if (cmd.hideConsole)   hideConsoleWindow(true);   // 启动脚本要求：共享控制台也藏
else                        hideConsoleWindow(false);  // 只在「控制台独占」（双击）时藏
```

`hideConsoleWindow(true)` 是为了掩盖「从 .bat 启动时控制台属于 cmd」这种情况——
不藏的话，用着 Qt 窗口旁边就挂着一个黑框。想保留窗口看日志：
`attendance_server.exe --keep-console`，或双击 `启动-调试.bat`。

> 不需要黑框也能看日志：控制台左侧「运行日志」页就是同一份日志（LogHub），
> 另外全量写在 `logs/server-YYYYMMDD.log` 里。

## 5.11 空数据状态（重要）

清空场次后首页曾经整页报「服务端返回的数据结构异常」，原因有两个：

1. 前端 `validDataset()` 要求 `sessions.length > 0`，把「还没有场次」误判成数据损坏；
2. 服务端在没有场次时返回 `latest: {}`，空对象在 JS 里是 truthy，
   导致「最近一场」卡片去读 `latest.session.date` 而抛异常。

修复：

- 服务端：`latest` 无数据时返回 **`null`**，契约明确；
- 前端：`validDataset` 只校验 `meta` 为对象、两个数组存在，**允许空数组**；
- `computeStats` 在 `totalSlots = 0` 时 `avgRate` 给 0（不再出现 `NaN%`）；
- 「最近一场」卡片在无场次时显示空状态：「还没有任何场次 / 在「场次」页新建一场，或导入 CSV」；
- 折线图与柱状图在空数据时直接清空画布（`Math.max(...[])` 是 `-Infinity`，会算出 NaN 坐标）。

现在 0 场次时首页正常显示：4 张 KPI 卡都是 0、座位分布显示占位提示、图表区留白。

---
## 5.12 WPS 表单签到（正式渠道）

学生在 WPS 表单里填签到，老师把回收结果导入系统——这是**不依赖网页、不依赖公网**的签到方式，
适合断网应急、事后补录，或学生不方便打开网页时。

### 用起来

后台左侧 **「📋 WPS 表单签到」** → `wps-import.html`：

1. 选要导入的场次；
2. 把 WPS 表单导出的数据粘进来（或选 CSV 文件）；
3. 点「开始导入」，页面给出逐行结果：已记录 / 重复跳过 / 未通过（带原因）。

表头用什么列名都行，按别名匹配：

| 列 | 必需 | 说明 |
| --- | --- | --- |
| 学号 | ✅ | 匹配学生 |
| 姓名 | | 仅用于日志 |
| 签到状态 | | 见下方映射 |
| 提交时间 / 备注 | | 存进事件证据 |

状态词映射：`请假/病假/事假` → 请假，`迟到` → 迟到，`早退` → 早退，
`缺勤/未到/旷课` → 缺勤，其它一律按「已到」。

示例文件：`docs/wps-form-sample.csv`。

### 接口

```http
POST /api/integrations/wps/import
Authorization: Bearer <管理员 token 或带 wps:pull 的机器凭证>

{ "kind": "checkins",
  "sessionId": 31,
  "csv": "学号,姓名,签到状态\n2024010101,吴逸江,已到",
  "force": false }
```

返回：`{total, accepted, duplicates, rejected, force, details:[{studentNo,name,status,outcome,message}]}`。

### 两个关键设计

**1. 走统一签到服务，不是直接写库**

每一行都经过 `CheckinService::submit()`，所以时间窗、幂等去重、事件留痕、考勤重算
与手动签到、微信 Bot 完全一致；导入内容在 `checkin_events` 里可查，`source=wps-form`。

**2. 补录历史要显式开关**

过去的场次早过了签到时间窗，直接导入会被 422 拒绝。页面上的
「补录历史场次（忽略签到时间窗）」勾选后才会带 `force: true`，且需要管理员权限
（或 `checkin:force` 作用域），不会偷偷绕过策略。

### 实时推送（Webhook，官方能力）

WPS 表单支持**数据推送**：有人提交时，WPS 直接把 JSON POST 到你的地址，不用导出。
这条路不依赖任何第三方项目——GitHub 上现有的 WPS 相关项目几乎都是「自动填表」方向
（`YingmoY/Apparition`、`nihaoaic/wpssubmit`、`hduLib/form-killer`），没有做「表单 → 业务系统」同步的。

启用步骤：

1. 后台「📋 WPS 表单签到」→ **生成 / 重置回调令牌**；
2. 复制页面给出的回调地址（形如 `https://你的域名/api/integrations/wps/webhook?token=xxx`）；
3. 在 WPS 表单里：设置 → 数据推送 → 粘贴地址 → 保存。

| 接口 | 说明 |
| --- | --- |
| `POST /api/integrations/wps/webhook/:token` | WPS 回调入口（推荐：令牌在路径里，不会被输入框截断） |
| `POST /api/integrations/wps/webhook?token=…` | 同上，令牌在查询串 |
| 任意 | 带 `bind_code` 的请求 → 原样回显，用于 WPS「校验并绑定」 |
| `POST /api/admin/integrations/wps/webhook` | 生成/重置令牌，可传 `sessionId` 钉死目标场次 |

字段识别是**模糊匹配**：key 里含「学号」「姓名」「今日状态/签到状态」「提交时间」「备注」即可，
所以 WPS 改字段标题（例如「学号（必填）」）也不影响。

两个相关设置：

| 设置项 | 作用 |
| --- | --- |
| `wps.sessionId` | 推送固定导入哪一场；不设则按推送里的日期匹配当天场次 |
| `wps.webhookForce` | 设为 `1` 时补录历史（忽略签到时间窗）；课堂当天推送不需要开 |

> 前提：你的回调地址要能被 WPS 从公网访问（最好 https），且 WPS 套餐支持数据推送。
> 局域网/内网机器收不到推送，这种情况继续用 CSV 导入或 `scripts/wps-sync.ps1`。
### 公网出口：cpolar 隧道

WPS 要能访问到你的回调地址。本机没有公网 IP 时，用 cpolar 拉一条隧道：

```powershell
# 把本地 80 端口（审核站）暴露出去，并打印可粘贴的回调地址
powershell -ExecutionPolicy Bypass -File scripts\cpolar-tunnel.ps1 -Port 80

# 停掉隧道
powershell -ExecutionPolicy Bypass -File scripts\cpolar-tunnel.ps1 -Stop
```

脚本会输出形如：

```
回调地址：https://2e6b2bd0.r8.cpolar.top/api/integrations/wps/webhook?token=9d74a1…
```

把它填进 WPS 表单 → 设置 → 数据推送即可。

**审核模式下也能用**：`review` 模式默认把 `/api` 全关，但单独放行了
`/api/integrations/wps/webhook`（它自己有令牌校验），所以隧道指向审核站也能收推送。

取令牌/看地址（审核模式下后台页面不可用，用这个）：

```powershell
.\build\attendance_server.exe --wps-webhook          # 打印令牌与回调地址
.\build\attendance_server.exe --wps-webhook --rotate # 换新令牌（旧的立即失效）
```

> cpolar 免费版每次重启地址都会变（`xxxx.rN.cpolar.top`）。地址变了要回 WPS 改一次。
> 想固定：cpolar 配置里已有自定义域名 `zaixuexidefish.cc`，需把隧道目标端口和证书对齐。
### 模板与脚本（WPS 没有开放接口，能自动的都做了）

| 文件 | 作用 |
| --- | --- |
| `docs/wps-form-template.md` | 表单模板规范：5 道题、题型、选项、必填、建表设置 |
| `docs/wps-form-template.csv` | 示例导出格式，可直接用来试导入 |
| `scripts/wps-form.ps1` | 一键准备：题目清单复制到剪贴板 + 打开 WPS 表单创建页 |
| `scripts/wps-sync.ps1` | 一键入库：找最新导出 CSV → 调导入接口；`-Watch` 常驻监听 |

```powershell
# 1) 建表单：复制清单 + 打开 WPS 表单页，照着粘，约 1 分钟
powershell -ExecutionPolicy Bypass -File scripts\wps-form.ps1

# 2) 收数据：WPS 后台导出 CSV 后，一条命令入库
powershell -ExecutionPolicy Bypass -File scripts\wps-sync.ps1 -Csv 导出.csv -SessionId 31

# 3) 常驻：每 15 秒看一次 Downloads 里最新的 CSV，有更新就自动入库
powershell -ExecutionPolicy Bypass -File scripts\wps-sync.ps1 -Watch
```

`wps-sync.ps1` 会自己从 CSV 第一行猜日期并匹配当天场次；匹配不到会提示用 `-SessionId` 指定。
补录历史场次加 `-Force`。重复同步是安全的（幂等键 `wps-<日期>-<学号>`）。

> 关于「全自动」的边界：WPS 表单没有对外开放 API，
> **创建表单**和**下载数据**这两步必须经过 WPS 网页。
> 脚本能覆盖的是「建表前的准备」和「拿到文件后的入库」，
> 中间那次点击浏览器导出省不掉。要做到零点击，只能走 WPS 开放平台授权或浏览器自动化。
### 幂等：可以反复导入

幂等键是 `wps-<场次日期>-<学号>`，所以：

- 第一次导入 → 已记录；
- 再导入一次 → 全部「重复跳过」，不会产生重复考勤，也不会刷爆事件表。

> 顺带修掉一个老问题：**被拒绝的尝试原先会占住幂等键**，
> 导致先被时间窗拒一次、之后开补录时永远补不进去。现在拒绝记录不占用键，
> 系统会换下一个候选键重试。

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
├─ tests/           release-smoke.ps1（108 项）、review-mode-check.ps1（42 项）、wps-fixes-check.ps1（33 项）、UI 回归；旧版 e2e 已删除（git 历史可找回）
├─ scripts/         运维/开发脚本（check-encoding.ps1：检查 .ps1/.bat 的 UTF-8 BOM）
└─ docs/            ARCHITECTURE.md（架构地图）、CPP-后端写法笔记.md（写法与取舍）、API.md、UI-CONTRACT.md、测试报告.md
```

---

## 8. 配置与数据

`data/config.json`（桌面控制台首次启动服务时写入）：

```json
{
  "host": "0.0.0.0",
  "port": 8080,
  "autoStartService": true,
  "openBrowserOnStart": false,
  "siteMode": "app",
  "trustedProxies": "127.0.0.1, ::1"
}
```

- `trustedProxies`：可信反向代理（逗号分隔的 IP 或 IPv4 CIDR）。**只有来自这些地址的请求**
  才采信 `X-Forwarded-For` / `X-Real-IP`；直连客户端伪造转发头不会改变限流身份。
  默认信任本机回环（cpolar / ngrok 等隧道客户端跑在本机）；把服务挂到别的机器/网关后面时，
  把那个代理地址加进来，否则公网用户会共享代理那一个限流桶；
- 数据库：`data/attendance.db`（首次启动自动建表 + 种子数据）；
- 备份：`data/backups/attendance-YYYYMMDD-HHmmss.db`；
- 日志：`logs/server-YYYYMMDD.log`，按天滚动，同时在内存环形缓冲（4000 条）里供界面实时展示。

---

## 9. 安全要点

- 密码：PBKDF2-HMAC-SHA256，16 字节随机盐、120000 次迭代、常量时间比较；
- 会话：32 字节随机 Token，7 天（记住我）/ 12 小时（否则），改密即撤销该用户全部 Token；
- 登录限流：同 IP + 用户名 60 秒内 5 次失败后拒绝；全局限流按「客户端 IP + 接口类别」滑动窗口
  （`/api/auth/` 10 次/分、其它 API 60 次/分），客户端 IP 只在请求来自 `trustedProxies` 时才取转发头，
  直连请求一律以 socket 对端地址为准；
- SQL：全部参数化；数据库浏览的 SQL 控制台只允许 `SELECT/WITH/PRAGMA/EXPLAIN`；
- 静态资源：目录穿越防护、`nosniff` / `X-Frame-Options: DENY` / `Referrer-Policy: no-referrer`；
- 日志与响应不输出密码、Token 原文；数据库浏览里 `password_hash` 固定显示 `***`。

---

## 9.5 安全与哈希

- 密码：PBKDF2-HMAC-SHA256、16 字节随机盐、**240000 次迭代**（v2.2 从 120000 提升）；
  老哈希登录成功后自动按新参数重算（透明升级），无需强制改密；
- 判重哈希：签到幂等键为 `v1|渠道|场次|学生|分钟` 的 SHA-256，**并带碰撞检测**——
  同键不同人/不同场时不会误判为重复，而是换键继续写入并写警告日志；
- 机器凭证：32 字节随机（`ov_` 前缀），库里只存 SHA-256 哈希；
- 会话：Cookie 为 HttpOnly，XSS 拿不到令牌。

## 10. 验收

```powershell
powershell -ExecutionPolicy Bypass -File tests\release-smoke.ps1
```

会复制一份生产库到 `tests/tmp/` 上跑 67 项断言（公共接口、鉴权权限、报告自洽、后台 CRUD、
考勤重算、用户管理、日志、数据库、设置、导入导出、备份、改密注销），不动真实数据。

UI 回归：`node tests\cdp-admin.mjs`（后台逐页截图）与 `tests\capture-window.ps1`（桌面控制台截图）。

WPS 归档 / 答卷改人 / 备注落库 / 限流回归（临时库 + 临时端口，33 项断言）：

```powershell
powershell -ExecutionPolicy Bypass -File tests\wps-fixes-check.ps1
```

覆盖：归档被拒绝时记录留在暂存池并回传原因、归档成功后进入考勤、已归档答卷改人撤销旧学生考勤（其它渠道写的不动）、
直连伪造 `X-Forwarded-For` 无法换限流桶、可信代理按真实 IP 分桶。

---

## 11. 常见问题

**端口被占用** → 控制台里改端口后重新启动，或 `-Port 8090`。
**手机打不开** → 监听地址用 `0.0.0.0`，并放行 Windows 防火墙。
**忘记管理员密码** → 桌面控制台 → 用户 → 选中账号 → 重置密码（需已登录的桌面端，本机可用）。
**想恢复演示版行为** → 解注释 `login.html` 的演示区块与 `index.html` 的 `data.js` 引用，
并恢复 `login.js` 里的 `bindDemoAccounts()`；生产环境请勿这样做。

## 项目结构（v3）

~~~
server/
  api/        接口层（路由、鉴权、序列化，响应统一 {ok,data,error}）
  service/    业务用例（签到、暂存、报告、集成）
  db/         数据访问（SQL + 仓储实现）
  domain/     模型与考勤规则（纯逻辑）
  http/       HTTP 协议层（连接、限流、静态文件）
  ui/         Qt 桌面控制台（五个标签页，直连数据库/服务）
  ports/      抽象接口（为替换实现预留）
  core/       基础设施（配置、日志、错误码）
web/
  src/js/core/        网络层、DOM、格式化
  src/js/entries/     每页一个 ES Module 入口
  src/js/features/    页面特性模块（admin/util 等）
  src/css/            样式（tokens/base/components 逐步拆分中）
docs/         API、表单模板、重构方案
tests/        冒烟（101 项）与审核模式（42 项）测试
~~~

前端约定：**全局库（charts/sky）用经典脚本，页面逻辑一律 ES Module 单入口**。

## 一键自检

~~~powershell
powershell -ExecutionPolicy Bypass -File scripts/check.ps1
~~~

依次执行 6 步，任一步失败立即退出非零：

1. 停旧进程
2. 构建后端
3. 语法检查：前端 JS（16 个）+ PowerShell 脚本（16 个）
4. 冒烟测试：108 项
5. 审核模式测试：42 项
6. 前端 UI 回归：无头浏览器跑欢迎页/报告页/后台 11 视图，再做按钮动作检查（WPS 保存、学生搜索、设置保存、考勤批量）

UI 回归用真实无头浏览器跑：欢迎页口令框 → 报告页签到榜/KPI/图表 → 后台 11 个视图逐个切换，
任何 JS 异常或元素缺失都会让自检失败（这类问题 API 测试测不出来）。

## 安全基线

- 应用层滑动窗口限流：按 `X-Forwarded-For` 分桶（隧道场景取真实 IP），本机直连豁免
- 登录失败按「IP+账号」计数，超限 429
- SQL 全部参数绑定；动态表名/列名经白名单 + 转义
- 响应头：`X-Content-Type-Options` / `X-Frame-Options: DENY` / `Referrer-Policy`
- 审核模式只放行 `/api/health` 与 WPS 推送端点，其余 `/api/**` 一律 404
