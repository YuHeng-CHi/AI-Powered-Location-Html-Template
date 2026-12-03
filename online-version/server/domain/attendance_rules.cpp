// ============================================================
// domain/attendance_rules.cpp
// 职责：考勤规则：状态白名单、出勤率/缺勤率口径
// 约定：保持无副作用、可单元测试
// ============================================================
#include "attendance_rules.h"

#include <QDate>
#include <QStringList>

#include <cmath>

namespace ov::rules {

double roundOne(double value)
{
    return std::round(value * 10.0) / 10.0;
}

QString statusForRate(double rate)
{
    if (rate >= kRateOk)
        return QStringLiteral("ok");
    if (rate >= kRateWarn)
        return QStringLiteral("warn");
    return QStringLiteral("bad");
}

int weekdayFromIsoDate(const QString &isoDate)
{
    const QDate date = QDate::fromString(isoDate, Qt::ISODate);
    if (!date.isValid())
        return 0;
    return date.dayOfWeek() - 1;
}

double StatusCounts::absentRate() const
{
    const int denominator = total() - leave - special;
    if (denominator <= 0)
        return 0.0;
    return roundOne(absent * 100.0 / denominator);
}

double StatusCounts::rate() const
{
    // 出勤率 = 实到 / (应到 - 请假 - 特殊情况)：请假与特殊情况属于「获批缺席」，不拉低出勤率
    const int denominator = total() - leave - special;
    return denominator > 0 ? roundOne(present * 100.0 / denominator) : 0.0;
}

QStringList statusKeys()
{
    static const QStringList keys = {
        QStringLiteral("present"), QStringLiteral("late"), QStringLiteral("early"),
        QStringLiteral("leave"),    QStringLiteral("special"), QStringLiteral("absent"),
    };
    return keys;
}

bool isValidStatus(const QString &status)
{
    return statusKeys().contains(status);
}

int statusRank(const QString &status)
{
    if (status == QLatin1String("present"))
        return 5;
    if (status == QLatin1String("late"))
        return 3;
    if (status == QLatin1String("early"))
        return 2;
    if (status == QLatin1String("leave"))
        return 1;
    if (status == QLatin1String("special"))
        return 1;
    return 0; // absent
}

} // namespace ov::rules
