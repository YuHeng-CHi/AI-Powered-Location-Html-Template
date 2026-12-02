// ============================================================
// ui/theme.h
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#pragma once

#include <QString>

namespace ov::ui {

/// 桌面控制台配色（与 Web 后台保持同一套设计语言：深海蓝 + 海浪青 + 银杏金）。
namespace theme {
inline constexpr const char *kBackground = "#eef4f9";
inline constexpr const char *kPanel = "#ffffff";
inline constexpr const char *kInk = "#1e3a52";
inline constexpr const char *kInk2 = "#5b748c";
inline constexpr const char *kInk3 = "#93a9bd";
inline constexpr const char *kLine = "#dbe6f0";
inline constexpr const char *kLeaf = "#2a9d8f";
inline constexpr const char *kLeafDeep = "#1f7a6e";
inline constexpr const char *kSky = "#5aa9e6";
inline constexpr const char *kSkyDeep = "#2f7fc1";
inline constexpr const char *kGinkgo = "#f4a83d";
inline constexpr const char *kVermilion = "#e76f51";
} // namespace theme

/// 全局样式表（应用级浅色主题）。
QString styleSheet();

/// 等宽字体族名（日志与 SQL 用）。
QString monoFontFamily();

} // namespace ov::ui
