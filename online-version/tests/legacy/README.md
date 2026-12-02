# 历史 QA 脚本（演示版时期）

这里的脚本对应 **正式发布版之前** 的联网版：当时登录页公开演示账号、
`index.html` 加载 `src/js/data.js` 作为离线兜底、CSV 导入只改浏览器内存。

正式发布版已经把这些演示行为下线（见仓库根 `README.md` 的「从演示版到发布版」一节），
因此这些断言会失败，属于预期。保留它们是为了追溯当时的验收口径。

当前版本的验收脚本：

- `tests/release-smoke.ps1` —— 接口与后台管理的冒烟测试（会自建临时数据库）
- `tests/cdp-admin.mjs` —— 后台 WebUI 逐页截图与 JS 报错采集
- `tests/cdp-probe.mjs` —— 任意页面表达式探针（移动端布局回归用）
- `tests/capture-window.ps1` —— Qt6 桌面控制台窗口截图（DPI 感知）
