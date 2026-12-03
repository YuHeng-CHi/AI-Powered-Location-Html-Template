// ============================================================
// api/serialize.cpp
// 职责：HTTP 接口层：解析请求、鉴权、调用 service、序列化响应（协议 v2：{ok,data,error}）
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#include "serialize.h"

#include "domain/attendance_rules.h"

#include <QDate>

namespace ov::api {

QString displayDate(const QString &isoDate)
{
    const QDate date = QDate::fromString(isoDate, Qt::ISODate);
    if (!date.isValid())
        return isoDate;
    return QStringLiteral("%1/%2").arg(date.month()).arg(date.day());
}

QJsonObject toJson(const StudentRow &row)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(row.id));
    object.insert(QStringLiteral("studentNo"), row.studentNo);
    object.insert(QStringLiteral("name"), row.name);
    return object;
}

QJsonObject toJson(const SessionRow &row)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(row.id));
    object.insert(QStringLiteral("date"), row.date);
    object.insert(QStringLiteral("dateLabel"), displayDate(row.date));
    object.insert(QStringLiteral("course"), row.course);
    object.insert(QStringLiteral("total"), row.total);
    object.insert(QStringLiteral("present"), row.present);
    object.insert(QStringLiteral("late"), row.late);
    object.insert(QStringLiteral("early"), row.early);
    object.insert(QStringLiteral("absent"), row.absent);
    object.insert(QStringLiteral("leave"), row.leave);
    object.insert(QStringLiteral("special"), row.special);
    object.insert(QStringLiteral("rate"), rules::roundOne(row.rate));
    object.insert(QStringLiteral("avgTime"), row.avgTime);
    object.insert(QStringLiteral("weekday"), row.weekday);
    object.insert(QStringLiteral("realtime"), row.realtime);
    object.insert(QStringLiteral("windowStart"), row.windowStart);
    object.insert(QStringLiteral("windowEnd"), row.windowEnd);
    object.insert(QStringLiteral("classroomId"), QJsonValue(row.classroomId));
    return object;
}

QJsonObject toJson(const UserRow &row)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(row.id));
    object.insert(QStringLiteral("username"), row.username);
    object.insert(QStringLiteral("displayName"), row.displayName);
    object.insert(QStringLiteral("role"), row.role);
    object.insert(QStringLiteral("createdAt"), row.createdAt);
    object.insert(QStringLiteral("lastLoginAt"), row.lastLoginAt);
    return object;
}

QJsonObject toJson(const AuditRow &row)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(row.id));
    object.insert(QStringLiteral("username"), row.username);
    object.insert(QStringLiteral("action"), row.action);
    object.insert(QStringLiteral("detail"), row.detail);
    object.insert(QStringLiteral("ip"), row.ip);
    object.insert(QStringLiteral("createdAt"), row.createdAt);
    return object;
}

QJsonObject toJson(const ClassroomRow &row)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(row.id));
    object.insert(QStringLiteral("name"), row.name);
    object.insert(QStringLiteral("latitude"), row.latitude);
    object.insert(QStringLiteral("longitude"), row.longitude);
    object.insert(QStringLiteral("radiusM"), row.radiusM);
    object.insert(QStringLiteral("accuracyLimitM"), row.accuracyLimitM);
    object.insert(QStringLiteral("note"), row.note);
    return object;
}

QJsonObject toJson(const ApiClientRow &row)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(row.id));
    object.insert(QStringLiteral("name"), row.name);
    object.insert(QStringLiteral("scopes"), row.scopes);
    object.insert(QStringLiteral("boundIp"), row.boundIp);
    object.insert(QStringLiteral("revoked"), row.revoked);
    object.insert(QStringLiteral("createdAt"), row.createdAt);
    object.insert(QStringLiteral("lastUsedAt"), row.lastUsedAt);
    return object;
}

QJsonObject toJson(const IdentityRow &row)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(row.id));
    object.insert(QStringLiteral("channel"), row.channel);
    object.insert(QStringLiteral("externalId"), row.externalId);
    object.insert(QStringLiteral("studentId"), QJsonValue(row.studentId));
    object.insert(QStringLiteral("createdAt"), row.createdAt);
    return object;
}

QJsonObject toJson(const CheckinEventRow &row)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(row.id));
    object.insert(QStringLiteral("channel"), row.channel);
    object.insert(QStringLiteral("sessionId"), QJsonValue(row.sessionId));
    object.insert(QStringLiteral("studentId"), QJsonValue(row.studentId));
    object.insert(QStringLiteral("status"), row.status);
    object.insert(QStringLiteral("occurredAt"), row.occurredAt);
    object.insert(QStringLiteral("receivedAt"), row.receivedAt);
    object.insert(QStringLiteral("confidence"), row.confidence);
    object.insert(QStringLiteral("idempotencyKey"), row.idempotencyKey);
    object.insert(QStringLiteral("result"), row.result);
    object.insert(QStringLiteral("reason"),
                  row.reason.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(row.reason));
    object.insert(QStringLiteral("evidence"),
                  QJsonDocument::fromJson(row.evidenceJson.toUtf8()).object());
    return object;
}

QJsonObject toJson(const auth::AuthUser &user)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(user.id));
    object.insert(QStringLiteral("username"), user.username);
    object.insert(QStringLiteral("displayName"), user.displayName);
    object.insert(QStringLiteral("role"), user.role);
    object.insert(QStringLiteral("studentId"), QJsonValue(user.studentId));
    object.insert(QStringLiteral("lastLoginAt"), user.lastLoginAt);
    return object;
}

} // namespace ov::api
