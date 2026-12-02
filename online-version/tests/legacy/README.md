# tests/legacy · 已废弃的历史脚本

这里的脚本属于「正式版重构之前」的旧测试（e2e / 截图），它们：

- 读取的是**旧的平铺响应字段**（现在接口统一为 `{ok,data,error}` 包络）；
- 依赖已被移除的页面/功能（扫码、演示数据、座位接龙等）；
- **不在** `scripts/check.ps1` 的自检范围内，跑失败属正常。

现行测试请用：

- `tests/release-smoke.ps1`（101 项接口断言）
- `tests/review-mode-check.ps1`（42 项审核模式断言）
- `tests/ui-regression.ps1`（无头浏览器 UI 回归 + 按钮动作检查）

保留这些脚本只为查阅历史断言；若要恢复它们的价值，需要先按新协议改写。
