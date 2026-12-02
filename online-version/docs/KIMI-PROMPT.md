# 给 Kimi 的提示词（Qt 桌面控制台视觉重做）

> **用法**：把下面「提示词正文」整段复制粘贴给 Kimi（kimi.com 或任意支持长上下文的 Kimi 端点）。
> 正文是自包含的——Kimi 不需要访问仓库，就能直接产出可替换的 QSS。
> 产出回来后，只需要替换 `server/ui/theme.cpp` 里的样式并微调几处尺寸常量。

---

## 提示词正文（从下一行开始，整段复制）

你是一位资深桌面软件视觉设计师，同时精通 Qt Widgets 的 QSS（Qt Style Sheets）。
请为一个 **Qt 6 Widgets + C++17** 的校园课堂签到系统「服务端控制台」重做视觉设计。

你的输出会被工程师**直接粘贴进代码**，所以必须严格服从下面的技术约束与格式要求，不要写伪代码、不要杜撰不存在的控件类型。

### 一、项目背景

- 产品：课堂签到小助手 · 正式发布版 v2.2.0。
- 这是**教师/管理员在电脑上运行的后台服务端控制台**：一键启动本地 HTTP 服务、看日志、翻数据库、维护学生/场次/考勤/用户。
- 使用者：30–50 岁的老师，非技术用户。他们只关心三件事：**服务有没有起来、数据对不对、出错在哪看**。
- 另一个界面是浏览器里的 Web 后台（浅色、青绿主色、圆角卡片），桌面端要与它气质一致，不要做成 IDE 或黑客风格。

### 二、技术硬约束（违反即不可用）

1. 技术栈固定：**Qt 6 Widgets**，纯 QSS + 标准控件。**不引入任何第三方控件库**，不要求自绘（paintEvent），不要求动画。
2. 视觉通过 **QSS** 实现。Qt 的 QSS 是 CSS 子集，**不支持**：flex / grid、box-shadow、transform、渐变动画、CSS 变量、`calc()`、`:has()`、伪元素 `::before/::after`。可以用：颜色、border、border-radius、padding/margin、font-*、background-color、qlineargradient、selection-*，以及 `:hover` `:pressed` `:disabled` `:focus` `:selected` `:checked` 等状态。
3. 只允许修改**样式**和**少量尺寸常量**，不能改变控件树，也不能要求工程师新增控件。
4. 窗口基准尺寸 **1320 × 880**，必须适配 150% / 200% 缩放的 Windows（字号、间距用整数 px）。
5. 中文界面，正文字体 `Microsoft YaHei UI`；日志与数字用等宽字体。

### 三、现有界面事实（请按此设计，不要重新发明结构）

**顶部 Header（一张圆角卡片，高约 60px）**
- 左：图标 🛠 + 两行标题「服务端控制台」/「课堂签到小助手 · 正式发布版 v2.2.0」
- 中：`地址` 输入框（120px）· `端口` 数字框（104px）
- 右：4 个按钮 ——【▶ 一键启动服务】（主操作，实心绿）【■ 停止】【打开浏览器】【复制地址】

**8 个页签**：总览 · 运行日志 · 数据库 · 学生 · 场次 · 考勤 · 用户 · 设置

| 页签 | 内容 |
| --- | --- |
| 总览 | 4 张统计卡（学生人数 / 考勤场次 / 考勤记录 / 后台用户；大数字 26px + 说明文字）；两张并排 GroupBox：「最近一场签到」「服务运行状态」；底部 GroupBox「快捷操作」放 4 个按钮 |
| 运行日志 | 深色日志区（等宽 12px）+ 工具条：级别下拉、关键字输入、暂停、清屏、另存为、自动滚动勾选 |
| 数据库 | 左侧表清单（QListWidget，约 220px）+ 右侧数据表（QTableView）+ 分页；下方只读 SQL 输入框与结果表；QSplitter 可拖动 |
| 学生 | 搜索框 + 新增 / 编辑 / 删除 / 导入 / 导出 按钮 + 表格 |
| 场次 | 筛选 + 新建场次（日期 / 课程 / 时间）+ 表格 |
| 考勤 | 场次下拉 + 全部到场 / 缺勤 / 请假 批量按钮 + 状态列下拉 + 保存 |
| 用户 | 用户名 / 显示名 / 角色 + 表格 + 新增 / 重置密码 / 删除 |
| 设置 | 左「班级信息」表单；右「运行与维护」按钮区（备份、打开数据目录等） |

**底部状态栏**：左「● 服务运行中 · http://127.0.0.1:8080/」，中「请求 128 次 · 错误 0 次」，右「数据库：attendance.db」

**现有 QSS 用到的 objectName（必须全部保留，可新增）**：
`card`、`statCard`、`primary`、`danger`、`gold`、`hint`、`sectionTitle`、`logView`；
另外两个选择器 `pageTitle`、`pageSub` 当前已定义但未使用——你可以用它们给页面加标题层，也可以删掉。

### 四、现有配色（品牌基线，可微调明度，不要换色相）

| 名字 | 色值 | 用途 |
| --- | --- | --- |
| 背景 | `#EEF4F9` | 窗口底 |
| 卡片 | `#FFFFFF` | 内容区 |
| 描边 | `#DBE6F0` | 卡片 / 输入框边框 |
| 主文字 | `#1E3A52` | 标题、正文 |
| 次文字 | `#5B748C` | 表头、说明 |
| 弱文字 | `#93A9BD` | 占位、辅助 |
| 主色（青绿） | `#2A9D8F` | 主按钮、成功、运行中 |
| 次色（天蓝） | `#5AA9E6` | 链接、次操作、聚焦 |
| 警示（琥珀） | `#F4A83D` | 提醒（非错误） |
| 危险（朱砂） | `#E76F51` | 删除、错误 |
| 日志底 | `#0F1720` | 深色代码区 |

### 五、设计要求

1. **信息层级**：一屏只能有 1 个视觉焦点（主按钮）；页面标题 > 卡片标题 > 正文 > 辅助说明，靠字号 + 字重 + 颜色三层拉开，不要靠大色块。
2. **密集数据可读**：表格行高 28px；表头 11px 加粗、底色比正文略深；斑马纹极淡；选中行用主色的浅实色（如 `#E6F4F1`，QSS 不支持透明度）。
3. **状态可辨**：服务运行 / 停止、签到 正常 / 迟到 / 早退 / 缺勤 / 请假，都要有明确颜色 + 文字，不能只靠颜色。
4. **控件态齐全**：每个可交互控件必须有 hover / pressed / disabled / focus 四种状态；禁用态要一眼看出不能点。
5. **空状态**：总览的「最近一场签到」在无数据时不能只显示一个「—」，要给出引导文案。
6. **间距节奏**：统一 8px 栅格；卡片内边距 16、卡片间距 12、页面边距 14。
7. **圆角**：卡片 12px、输入框与按钮 8px（主按钮可 999 胶囊）。
8. 不要阴影（QSS 不支持），用 1px 描边 + 背景色差表达层次。

### 六、必须交付的 4 样东西（严格按格式）

**① 设计说明（300 字以内）**：说明你的配色与字号策略、你解决的最大问题是什么。

**② 完整 QSS**：输出一个 CSS 代码块（用三个反引号 + `css` 标记），内容必须能**整体替换** `theme.cpp` 里 `styleSheet()` 返回的字符串。要求：
- 保留现有全部选择器：`QWidget`、`QMainWindow`、`QToolBar`、`QPushButton`（含 `#primary` `#danger` `#gold`）、`QLineEdit` / `QSpinBox` / `QComboBox` / `QPlainTextEdit` / `QTextEdit`、`QTabWidget` / `QTabBar`、`QTableView` / `QTreeView` / `QHeaderView`、`QListWidget`、`QGroupBox`、`QFrame#card` / `QFrame#statCard`、`QLabel` 的各个 objectName、`QScrollBar`、`QStatusBar`、`QPlainTextEdit#logView`、`QToolTip`；
- 用 `/* ---------- 分区名 ---------- */` 注释分段；
- 不要出现变量、`var()`、`@media`、`!important`、`box-shadow`、`transform`、`flex`；
- 不要留 TODO 或省略号。

**③ 尺寸常量清单**：表格形式，列出需要工程师在 `main_window.cpp` 里改的数值（卡片内边距、统计卡最小高度、表格行高、日志字号等），每项给出「现在的值 → 建议值 + 为什么」。

**④ 8 个页签的线框说明**：每个页签 3–6 行文字描述布局与视觉重点（不需要画图），并标出该页的「主操作按钮」是哪个。

### 七、自检清单（交付前逐条确认）

- [ ] QSS 里没有 Qt 不支持的属性
- [ ] 所有原有 objectName 都还有对应样式
- [ ] 主按钮全局只有一种样式
- [ ] 禁用态与正常态对比明显
- [ ] 表头与正文可区分
- [ ] 深色日志区与浅色界面过渡自然（有 1px 描边）
- [ ] 没有纯装饰性的大渐变

### 八、禁止事项

- 不要建议换成 Qt Quick / QML / Web 嵌入。
- 不要建议引入 QSS 变量预处理器或第三方主题库。
- 不要输出 C++ 逻辑代码，只输出样式与尺寸建议。
- 不要重排页签顺序、不要增删功能。

---

## 附：短版提示词（想快速试一下时用）

```text
你是 Qt Widgets 视觉设计师。请为一个 Qt6 + C++17 的「课堂签到服务端控制台」重做 QSS 样式。
窗口 1320x880，8 个页签：总览 / 运行日志 / 数据库 / 学生 / 场次 / 考勤 / 用户 / 设置。
顶部是圆角卡片：标题 + 地址输入框 + 端口数字框 + 4 个按钮（主操作是实心绿「一键启动服务」）。
底部状态栏三段：服务地址 / 请求计数 / 数据库文件名。
品牌色：主 #2A9D8F，次 #5AA9E6，警示 #F4A83D，危险 #E76F51；
底色 #EEF4F9，卡片白，描边 #DBE6F0，主文字 #1E3A52，次文字 #5B748C。
约束：Qt QSS 不支持 flex / grid / box-shadow / transform / 伪元素，不要建议换 QML。
请输出：① 300 字设计说明 ② 一份可直接整体替换的完整 QSS（分节注释，保留 QPushButton / QTableView / QTabBar / QGroupBox / QScrollBar 等所有常用选择器）③ 表格行高、卡片间距等尺寸建议。
```

---

## 附录 A：现有 QSS 全文（强烈建议和正文一起粘给 Kimi）

Kimi 看不到仓库。把这段一起贴过去，它输出的就是**能直接替换**的样式，而不是凭空重写。

```css
QWidget {
    color: #1e3a52;
    font-family: "Microsoft YaHei UI", "PingFang SC", "Segoe UI", sans-serif;
    font-size: 13px;
}
QMainWindow, QDialog {
    background: #eef4f9;
}

/* ---------- 工具条 ---------- */
QToolBar {
    background: #ffffff;
    border: 0;
    border-bottom: 1px solid #dbe6f0;
    padding: 8px 12px;
    spacing: 8px;
}
QToolBar QLabel { color: #5b748c; font-size: 12px; }
QToolBar::separator {
    background: #e3ecf5;
    width: 1px;
    margin: 4px 8px;
}

/* ---------- 按钮 ---------- */
QPushButton {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-radius: 16px;
    padding: 7px 16px;
    min-height: 18px;
    color: #1e3a52;
    font-weight: 600;
}
QPushButton:hover { border-color: #5aa9e6; color: #2f7fc1; }
QPushButton:pressed { background: #f2f8fd; }
QPushButton:disabled { color: #a9bccd; border-color: #e6eef6; }
QPushButton#primary {
    background: #2a9d8f;
    border-color: #2a9d8f;
    color: #ffffff;
}
QPushButton#primary:hover { background: #1f7a6e; border-color: #1f7a6e; color: #ffffff; }
QPushButton#primary:disabled { background: #b8d8d3; border-color: #b8d8d3; }
QPushButton#danger { color: #b8402a; border-color: #f6d3ca; background: #fdeeea; }
QPushButton#danger:hover { background: #fbe2dc; }
QPushButton#gold { background: #f4a83d; border-color: #f4a83d; color: #43290a; }
QPushButton#gold:hover { background: #d98a1f; border-color: #d98a1f; color: #ffffff; }

/* ---------- 输入 ---------- */
QLineEdit, QSpinBox, QComboBox, QPlainTextEdit, QTextEdit {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-radius: 8px;
    padding: 6px 10px;
    selection-background-color: #bfe3f7;
    selection-color: #1e3a52;
}
QLineEdit:focus, QSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus, QTextEdit:focus {
    border-color: #5aa9e6;
}
QComboBox::drop-down { border: 0; width: 18px; }
QSpinBox { padding-right: 4px; }
QSpinBox::up-button, QSpinBox::down-button {
    width: 16px;
    border: 0;
    background: #f2f8fd;
}
QSpinBox::up-button:hover, QSpinBox::down-button:hover { background: #e2f0fb; }
QComboBox QAbstractItemView {
    border: 1px solid #dbe6f0;
    background: #ffffff;
    selection-background-color: #e6f4f1;
    selection-color: #1f7a6e;
    outline: 0;
}

/* ---------- 标签页 ---------- */
QTabWidget::pane {
    border: 1px solid #dbe6f0;
    border-radius: 12px;
    background: #ffffff;
    top: -1px;
}
QTabBar::tab {
    background: transparent;
    color: #5b748c;
    padding: 8px 16px;
    margin-right: 4px;
    border: 1px solid transparent;
    border-top-left-radius: 10px;
    border-top-right-radius: 10px;
    font-weight: 600;
}
QTabBar::tab:hover { color: #1e3a52; background: #eaf3fc; }
QTabBar::tab:selected {
    background: #ffffff;
    color: #1f7a6e;
    border: 1px solid #dbe6f0;
    border-bottom-color: #ffffff;
}

/* ---------- 表格 ---------- */
QTableView, QTreeView {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-radius: 10px;
    gridline-color: #eaf1f7;
    selection-background-color: #e6f4f1;
    selection-color: #1e3a52;
    alternate-background-color: #fbfdff;
}
QHeaderView::section {
    background: #f7fafd;
    color: #5b748c;
    border: 0;
    border-bottom: 1px solid #dbe6f0;
    border-right: 1px solid #eaf1f7;
    padding: 7px 10px;
    font-size: 11px;
    font-weight: 700;
}
QTableView QTableCornerButton::section { background: #f7fafd; border: 0; }

QListWidget {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-radius: 10px;
    outline: 0;
    padding: 4px;
}
QListWidget::item {
    color: #5b748c;
    padding: 7px 10px;
    border-radius: 8px;
}
QListWidget::item:hover { background: #eef6fd; color: #1e3a52; }
QListWidget::item:selected { background: #e6f4f1; color: #1f7a6e; font-weight: 700; }

/* ---------- 其它 ---------- */
QLabel#pageTitle { font-size: 17px; font-weight: 800; color: #1e3a52; }
QLabel#pageSub { color: #5b748c; font-size: 12px; }
QLabel#sectionTitle { font-size: 13px; font-weight: 700; color: #1e3a52; }
QLabel#hint { color: #93a9bd; font-size: 11px; }
QFrame#card {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-radius: 12px;
}
QFrame#statCard {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-radius: 12px;
}
QGroupBox {
    border: 1px solid #dbe6f0;
    border-radius: 12px;
    margin-top: 14px;
    padding: 14px 12px 12px;
    background: #ffffff;
    font-weight: 700;
}
QGroupBox::title {
    subcontrol-origin: margin;
    left: 12px;
    padding: 0 6px;
    color: #1e3a52;
}
QSplitter::handle { background: #e3ecf5; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #c9dbe9; border-radius: 5px; min-height: 28px; }
QScrollBar::handle:vertical:hover { background: #a9c4da; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: #c9dbe9; border-radius: 5px; min-width: 28px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QStatusBar { background: #ffffff; border-top: 1px solid #dbe6f0; color: #5b748c; }
QStatusBar::item { border: 0; }
QPlainTextEdit#logView {
    background: #0f1720;
    color: #cfe0ee;
    border: 1px solid #1d2b3a;
    border-radius: 10px;
    font-size: 12px;
}
QToolTip {
    background: #1e3a52;
    color: #ffffff;
    border: 0;
    padding: 5px 8px;
    border-radius: 6px;
}
```

## 附录 B：产出回传后怎么落地

1. 用 Kimi 给的 QSS 替换 `server/ui/theme.cpp` 里 `R"qss( ... )qss"` 中间的内容（只换中间，别动 `QStringLiteral` 那层）；
2. 按 Kimi 的「尺寸常量清单」在 `server/ui/main_window.cpp` 里微调（内边距、统计卡高度、行高等）；
3. 重新构建：`powershell -ExecutionPolicy Bypass -File ./build.ps1`；
4. 截图比对：`powershell -File tests/capture-window.ps1 -Exe build/attendance_server.exe -ExeArgs '--port 8090' -Out after.png`；
5. 回归：`powershell -NoProfile -ExecutionPolicy Bypass -File tests/release-smoke.ps1 -Port 8192`（应保持 89 项全过）。

> 备注：换皮只影响视觉，不碰业务逻辑。如果 Kimi 给出的 QSS 有语法错，Qt 会静默忽略出错的那几条规则——所以务必按附录 B 第 4 步截图确认。
