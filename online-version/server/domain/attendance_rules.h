// ============================================================
// domain/attendance_rules.h
// 职责：领域模型与考勤规则（纯逻辑，不依赖 DB / HTTP）
// 约定：保持无副作用、可单元测试
// ============================================================
#pragma once

// ============================================================
// 出勤规则：阈值、分级、统计口径。
// 所有"魔法数字"集中在这里；SQL 与路由不允许再出现 90/65 这类常量。
// 本文件不依赖任何 I/O，可直接单元测试。
// ============================================================

#include <QString>

namespace ov::rules {

/// 出勤率分级阈值：>=90 正常、>=65 关注、其余风险。
inline constexpr double kRateOk = 90.0;
inline constexpr double kRateWarn = 65.0;

/// 签到窗默认容差（分钟）：场次未配置 window_start/end 时以 avg_time 为基准前后扩展。
inline constexpr int kDefaultWindowBeforeMinutes = 30;
inline constexpr int kDefaultWindowAfterMinutes = 60;

/// 保留一位小数。
double roundOne(double value);

/// 出勤率分级 → "ok" / "warn" / "bad"。
QString statusForRate(double rate);

/// ISO 日期 → 0=周一 … 6=周日（非法日期返回 0）。
int weekdayFromIsoDate(const QString &isoDate);

/// 明细状态计数（与场次统计列一一对应）。
struct StatusCounts
{
    int present = 0;
    int late = 0;
    int early = 0;
    int absent = 0;
    int leave = 0;
    int special = 0;  ///< 特殊情况（备注）

    int total() const { return present + late + early + absent + leave + special; }
    /// 缺勤率 = 缺勤 / (应到 - 请假 - 特殊情况)，分母为 0 时返回 0
    double absentRate() const;
    /// 出勤率 = 正常到场 / 应到（与历史口径一致）。
    double rate() const;
};

/// 状态白名单（顺序即 UI 下拉顺序）。
QStringList statusKeys();
bool isValidStatus(const QString &status);

/// 状态强弱（用于"不允许降级覆盖"）：present > late > early > leave > absent。
int statusRank(const QString &status);

} // namespace ov::rules
