// ============================================================
// domain/geo.h
// 职责：领域模型与考勤规则（纯逻辑，不依赖 DB / HTTP）
// 约定：保持无副作用、可单元测试
// ============================================================
#pragma once

// ============================================================
// 地理围栏判定：纯计算，无 I/O，可直接单元测试。
// 供 CheckinService（channel=geo）与未来的 WPS/微信位置消息共用。
// ============================================================

#include <QString>

namespace ov::geo {

struct Point
{
    double latitude = 0.0;
    double longitude = 0.0;

    bool isValid() const;
};

/// 球面距离（Haversine，单位米）。
double distanceMeters(const Point &from, const Point &to);

struct FenceResult
{
    bool inside = false;
    double distanceM = 0.0;
    QString reason;   ///< 不在围栏内时给出 checkin::reason 里的码
};

/// 判定规则：accuracy 必须 <= accuracyLimit；距离必须 <= radius + accuracy 容差。
FenceResult evaluate(const Point &student, const Point &classroom, int radiusM, int accuracyM,
                     int accuracyLimitM);

/// 速度合理性：给定两点与时间差，返回 km/h（时间差为 0 时返回无穷大）。
double impliedSpeedKmh(const Point &from, const Point &to, qint64 seconds);

} // namespace ov::geo
