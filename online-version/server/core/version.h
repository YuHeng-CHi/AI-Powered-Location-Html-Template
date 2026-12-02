// ============================================================
// core/version.h
// 职责：基础设施：运行配置、日志、运行时状态
// 约定：全局单例需线程安全，测试可通过 reset 钩子重置
// ============================================================
#pragma once

// 版本号唯一来源：健康检查、页脚、导出文件、桌面控制台标题都引用它。
namespace ov {
inline constexpr char kAppVersion[] = "2.2.1";
inline constexpr char kAppName[] = "课堂签到小助手";
} // namespace ov
