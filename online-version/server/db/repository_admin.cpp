// ============================================================
// db/repository_admin.cpp
// 职责：仓储实现：admin 的读写 SQL
// 约定：所有用户输入走 addBindValue；动态表名/列名必须先过白名单再 quoteIdentifier
// ============================================================
#include "repository.h"
#include "repository_detail.h"

#include "auth/password.h"
#include "db/database.h"

#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QVariant>

#include <algorithm>
#include <cmath>

namespace ov {

using namespace detail;


// ============================================================
// 设置
// ============================================================

QString Repository::setting(const QString &key, const QString &fallback) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("SELECT value FROM settings WHERE key = ?"));
    query.addBindValue(key);
    if (!query.exec() || !query.next())
        return fallback;
    return query.value(0).toString();
}

bool Repository::setSetting(const QString &key, const QString &value, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "INSERT INTO settings (key, value) VALUES (?, ?) "
        "ON CONFLICT(key) DO UPDATE SET value = excluded.value"));
    query.addBindValue(key);
    query.addBindValue(value);
    if (!query.exec()) {
        setError(error, QStringLiteral("写入设置失败："), query);
        return false;
    }
    return true;
}

QJsonObject Repository::allSettings() const
{
    QJsonObject object;
    QSqlQuery query(connection());
    if (query.exec(QStringLiteral("SELECT key, value FROM settings ORDER BY key ASC"))) {
        while (query.next())
            object.insert(query.value(0).toString(), query.value(1).toString());
    }
    return object;
}

// ============================================================
// 审计
// ============================================================

bool Repository::appendAudit(qint64 userId, const QString &username, const QString &action,
                             const QString &detail, const QString &ip, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "INSERT INTO audit_log (user_id, username, action, detail, ip, created_at) "
        "VALUES (?, ?, ?, ?, ?, ?)"));
    query.addBindValue(userId > 0 ? QVariant(userId) : QVariant());
    query.addBindValue(username);
    query.addBindValue(action);
    query.addBindValue(detail);
    query.addBindValue(ip);
    query.addBindValue(auth::currentIsoString());
    if (!query.exec()) {
        setError(error, QStringLiteral("写入审计日志失败："), query);
        return false;
    }
    return true;
}

bool Repository::listAudit(int limit, int offset, QVector<AuditRow> *out, int *totalCount,
                           QString *error) const
{
    QSqlDatabase database = connection();
    if (totalCount) {
        QSqlQuery countQuery(database);
        if (countQuery.exec(QStringLiteral("SELECT COUNT(*) FROM audit_log"))
            && countQuery.next()) {
            *totalCount = countQuery.value(0).toInt();
        }
    }
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
        "SELECT id, username, action, detail, ip, created_at FROM audit_log "
        "ORDER BY id DESC LIMIT ? OFFSET ?"));
    query.addBindValue(qMax(1, limit));
    query.addBindValue(qMax(0, offset));
    if (!query.exec()) {
        setError(error, QStringLiteral("查询审计日志失败："), query);
        return false;
    }
    QVector<AuditRow> rows;
    while (query.next()) {
        AuditRow row;
        row.id = query.value(0).toLongLong();
        row.username = query.value(1).toString();
        row.action = query.value(2).toString();
        row.detail = query.value(3).toString();
        row.ip = query.value(4).toString();
        row.createdAt = query.value(5).toString();
        rows.append(row);
    }
    if (out)
        *out = rows;
    return true;
}


// ============================================================
// 概览
// ============================================================

QJsonObject Repository::overview() const
{
    QSqlDatabase database = connection();
    QJsonObject object;
    const auto scalar = [&database](const QString &sql) -> qint64 {
        QSqlQuery query(database);
        if (query.exec(sql) && query.next())
            return query.value(0).toLongLong();
        return 0;
    };

    object.insert(QStringLiteral("students"), QJsonValue(scalar(QStringLiteral(
                      "SELECT COUNT(*) FROM students"))));
    object.insert(QStringLiteral("sessions"), QJsonValue(scalar(QStringLiteral(
                      "SELECT COUNT(*) FROM checkin_sessions"))));
    object.insert(QStringLiteral("attendanceRecords"), QJsonValue(scalar(QStringLiteral(
                      "SELECT COUNT(*) FROM attendance_records"))));
    object.insert(QStringLiteral("users"), QJsonValue(scalar(QStringLiteral(
                      "SELECT COUNT(*) FROM users"))));
    object.insert(QStringLiteral("activeTokens"), QJsonValue(scalar(QStringLiteral(
                      "SELECT COUNT(*) FROM auth_tokens WHERE expires_at > '"
                      "1970-01-01T00:00:00'"))));
    object.insert(QStringLiteral("auditEntries"), QJsonValue(scalar(QStringLiteral(
                      "SELECT COUNT(*) FROM audit_log"))));

    {
        QSqlQuery query(database);
        if (query.exec(QStringLiteral(
                "SELECT date, course, present, total, rate FROM checkin_sessions "
                "ORDER BY date DESC, id DESC LIMIT 1"))
            && query.next()) {
            QJsonObject latest;
            latest.insert(QStringLiteral("date"), query.value(0).toString());
            latest.insert(QStringLiteral("course"), query.value(1).toString());
            latest.insert(QStringLiteral("present"), query.value(2).toInt());
            latest.insert(QStringLiteral("total"), query.value(3).toInt());
            latest.insert(QStringLiteral("rate"), roundOne(query.value(4).toDouble()));
            object.insert(QStringLiteral("latestSession"), latest);
        } else {
            object.insert(QStringLiteral("latestSession"), QJsonValue(QJsonValue::Null));
        }
    }

    const QFileInfo fileInfo(m_database.filePath());
    object.insert(QStringLiteral("dbPath"), m_database.filePath());
    object.insert(QStringLiteral("dbSize"), QJsonValue(fileInfo.exists() ? (double)fileInfo.size()
                                                                        : 0.0));
    object.insert(QStringLiteral("className"),
                  setting(QStringLiteral("class.name"), QStringLiteral("早八线代班")));
    object.insert(QStringLiteral("term"),
                  setting(QStringLiteral("class.term"), QString()));
    return object;
}


} // namespace ov
