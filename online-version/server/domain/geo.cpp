// ============================================================
// domain/geo.cpp
// 职责：领域模型与考勤规则（纯逻辑，不依赖 DB / HTTP）
// 约定：保持无副作用、可单元测试
// ============================================================
#include "geo.h"

#include "domain/checkin.h"

#include <QtMath>

namespace ov::geo {

bool Point::isValid() const
{
    return latitude >= -90.0 && latitude <= 90.0 && longitude >= -180.0 && longitude <= 180.0
        && !(qFuzzyIsNull(latitude) && qFuzzyIsNull(longitude));
}

double distanceMeters(const Point &from, const Point &to)
{
    // Haversine：地球半径取 6371000m，误差对教室级别（百米内）可忽略。
    constexpr double kEarthRadiusM = 6371000.0;
    const double lat1 = qDegreesToRadians(from.latitude);
    const double lat2 = qDegreesToRadians(to.latitude);
    const double dLat = lat2 - lat1;
    const double dLon = qDegreesToRadians(to.longitude - from.longitude);

    const double a = qPow(qSin(dLat / 2.0), 2.0)
        + qCos(lat1) * qCos(lat2) * qPow(qSin(dLon / 2.0), 2.0);
    return 2.0 * kEarthRadiusM * qAsin(qMin(1.0, qSqrt(a)));
}

FenceResult evaluate(const Point &student, const Point &classroom, int radiusM, int accuracyM,
                     int accuracyLimitM)
{
    FenceResult result;
    if (!student.isValid() || !classroom.isValid()) {
        result.reason = QString::fromLatin1(checkin::reason::kUntrustedSource);
        return result;
    }
    if (accuracyM < 0 || accuracyM > accuracyLimitM) {
        result.distanceM = distanceMeters(student, classroom);
        result.reason = QString::fromLatin1(checkin::reason::kLowAccuracy);
        return result;
    }

    result.distanceM = distanceMeters(student, classroom);
    // 定位误差计入容差：半径 + 精度，避免"人在教室但 GPS 抖出去"。
    const double allowed = qMax(1, radiusM) + qMax(0, accuracyM);
    if (result.distanceM > allowed) {
        result.reason = QString::fromLatin1(checkin::reason::kOutOfFence);
        return result;
    }
    result.inside = true;
    return result;
}

double impliedSpeedKmh(const Point &from, const Point &to, qint64 seconds)
{
    if (seconds <= 0)
        return 1e9;
    const double meters = distanceMeters(from, to);
    return (meters / static_cast<double>(seconds)) * 3.6;
}

} // namespace ov::geo
