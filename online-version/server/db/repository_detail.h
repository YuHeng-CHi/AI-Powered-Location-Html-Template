// ============================================================
// db/repository_detail.h
// 职责：仓储实现：detail 的读写 SQL
// 约定：所有用户输入走 addBindValue；动态表名/列名必须先过白名单再 quoteIdentifier
// ============================================================
#pragma once

// ============================================================
// Repository 实现的内部工具（只给 db/ 目录下的 *.cpp 用）。
// 放在头文件而不是匿名命名空间里，是为了让按聚合拆分后的多个
// repository_*.cpp 共享同一份 SQL 工具与行映射，避免复制粘贴。
// ============================================================

#include "domain/attendance_rules.h"
#include "domain/models.h"

#include <QJsonValue>
#include <QSqlError>
#include <QSqlQuery>
#include <QString>
#include <QStringList>
#include <QVariant>

namespace ov::detail {

/// 复习：所有 Repository 方法失败时都通过它把中文原因写回调用方。
inline void setError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

inline void setError(QString *error, const QString &prefix, const QSqlQuery &query)
{
    if (error)
        *error = prefix + query.lastError().text();
}

inline double roundOne(double value)
{
    return rules::roundOne(value);
}

inline int weekdayFromIsoDate(const QString &isoDate)
{
    return rules::weekdayFromIsoDate(isoDate);
}

/// 默认构造的 QString 是 null，绑定进 NOT NULL 列会变成 NULL；统一转成空串。
inline QString nonNull(QString value)
{
    if (value.isNull())
        value = QStringLiteral("");
    return value;
}

/// CSV 导入的字段都是字符串，JSON 里也可能是数字：两种都要能读成整数。
inline int jsonInt(const QJsonObject &object, const QString &key, int fallback = 0)
{
    const QJsonValue value = object.value(key);
    if (value.isDouble())
        return value.toInt(fallback);
    if (value.isString()) {
        bool ok = false;
        const int parsed = value.toString().trimmed().toInt(&ok);
        return ok ? parsed : fallback;
    }
    return fallback;
}

inline bool jsonBool(const QJsonObject &object, const QString &key, bool fallback = false)
{
    const QJsonValue value = object.value(key);
    if (value.isBool())
        return value.toBool();
    if (value.isString()) {
        const QString text = value.toString().trimmed().toLower();
        if (text == QLatin1String("true") || text == QLatin1String("1") || text == QLatin1String("是"))
            return true;
        if (text == QLatin1String("false") || text == QLatin1String("0") || text == QLatin1String("否"))
            return false;
    }
    if (value.isDouble())
        return value.toInt() != 0;
    return fallback;
}

inline QString quoteIdentifier(const QString &name)
{
    QString escaped = name;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

inline const QStringList &validStatuses()
{
    static const QStringList statuses = {
        QStringLiteral("present"), QStringLiteral("late"), QStringLiteral("early"),
        QStringLiteral("absent"), QStringLiteral("leave"), QStringLiteral("special"),
    };
    return statuses;
}

inline const QStringList &validRoles()
{
    static const QStringList roles = {
        QStringLiteral("admin"), QStringLiteral("student"),
    };
    return roles;
}

/// 场次查询的列顺序（readSession 依赖这个顺序，改动需同步）。
inline const char *kSessionColumns =
    "id, date, course, total, present, late, early, absent, leave_count, special_count, "
    "rate, avg_time, "
    "weekday, realtime, window_start, window_end, classroom_id";

inline SessionRow readSession(const QSqlQuery &query)
{
    SessionRow row;
    row.id = query.value(0).toLongLong();
    row.date = query.value(1).toString();
    row.course = query.value(2).toString();
    row.total = query.value(3).toInt();
    row.present = query.value(4).toInt();
    row.late = query.value(5).toInt();
    row.early = query.value(6).toInt();
    row.absent = query.value(7).toInt();
    row.leave = query.value(8).toInt();
    row.special = query.value(9).toInt();
    row.rate = rules::roundOne(query.value(10).toDouble());
    row.avgTime = query.value(11).toString();
    row.weekday = query.value(12).toInt();
    row.realtime = query.value(13).toInt() != 0;
    row.windowStart = query.value(14).toString();
    row.windowEnd = query.value(15).toString();
    row.classroomId = query.value(16).toLongLong();
    return row;
}

inline QJsonValue sqlValueToJson(const QVariant &value)
{
    if (value.isNull())
        return QJsonValue(QJsonValue::Null);
    switch (value.typeId()) {
    case QMetaType::Bool:
        return QJsonValue(value.toBool());
    case QMetaType::Int:
    case QMetaType::LongLong:
    case QMetaType::Short:
    case QMetaType::UInt:
    case QMetaType::ULongLong:
        return QJsonValue(static_cast<double>(value.toLongLong()));
    case QMetaType::Double:
    case QMetaType::Float:
        return QJsonValue(value.toDouble());
    case QMetaType::QByteArray:
        return QJsonValue(QString::fromLatin1(value.toByteArray().toBase64()));
    default:
        return QJsonValue(value.toString());
    }
}

} // namespace ov::detail
