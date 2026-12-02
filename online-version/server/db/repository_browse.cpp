// ============================================================
// db/repository_browse.cpp
// 职责：仓储实现：browse 的读写 SQL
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

namespace {

/// 允许后台「数据库」页浏览的表白名单。
/// 只读展示用：不在名单里的表一律拒绝，避免将来新增内部表被意外暴露。
const QStringList &browsableTables()
{
    static const QStringList tables = {
        QStringLiteral("students"),
        QStringLiteral("checkin_sessions"),
        QStringLiteral("attendance_records"),
        QStringLiteral("checkin_events"),
        QStringLiteral("session_seats"),
        QStringLiteral("users"),
        QStringLiteral("api_tokens"),
        QStringLiteral("identities"),
        QStringLiteral("wps_forms"),
        QStringLiteral("wps_staging"),
        QStringLiteral("settings"),
        QStringLiteral("audit_log"),
    };
    return tables;
}

bool isBrowsable(const QString &table)
{
    return browsableTables().contains(table);
}

} // namespace

// ============================================================
// 数据库可视化
// ============================================================

QStringList Repository::tableNames(QString *error) const
{
    QSqlQuery query(connection());
    if (!query.exec(QStringLiteral(
            "SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%' "
            "ORDER BY name ASC"))) {
        setError(error, QStringLiteral("读取表清单失败："), query);
        return {};
    }
    QStringList names;
    while (query.next()) {
        const QString name = query.value(0).toString();
        if (isBrowsable(name))
            names.append(name);
    }
    return names;
}

bool Repository::tableExists(const QString &table) const
{
    if (!isBrowsable(table))
        return false;
    return tableNames(nullptr).contains(table);
}

bool Repository::tableSchema(const QString &table, QJsonArray *out, QString *error) const
{
    if (!tableExists(table)) {
        setError(error, QStringLiteral("表不存在：") + table);
        return false;
    }
    QSqlQuery query(connection());
    if (!query.exec(QStringLiteral("PRAGMA table_info(%1)").arg(quoteIdentifier(table)))) {
        setError(error, QStringLiteral("读取表结构失败："), query);
        return false;
    }
    QJsonArray columns;
    while (query.next()) {
        QJsonObject column;
        column.insert(QStringLiteral("name"), query.value(1).toString());
        column.insert(QStringLiteral("type"), query.value(2).toString());
        column.insert(QStringLiteral("notNull"), query.value(3).toInt() != 0);
        column.insert(QStringLiteral("primaryKey"), query.value(5).toInt() != 0);
        columns.append(column);
    }
    if (out)
        *out = columns;
    return true;
}

bool Repository::tableRows(const QString &table, int limit, int offset, QJsonArray *out,
                           qint64 *totalCount, QString *error) const
{
    if (!tableExists(table)) {
        setError(error, QStringLiteral("表不存在：") + table);
        return false;
    }
    if (totalCount) {
        QSqlQuery countQuery(connection());
        if (countQuery.exec(QStringLiteral("SELECT COUNT(*) FROM %1").arg(quoteIdentifier(table)))
            && countQuery.next()) {
            *totalCount = countQuery.value(0).toLongLong();
        }
    }
    QSqlQuery query(connection());
    if (!query.exec(QStringLiteral("SELECT * FROM %1 LIMIT %2 OFFSET %3")
                        .arg(quoteIdentifier(table))
                        .arg(qMax(1, limit))
                        .arg(qMax(0, offset)))) {
        setError(error, QStringLiteral("读取表数据失败："), query);
        return false;
    }
    QJsonArray rows;
    while (query.next()) {
        const QSqlRecord record = query.record();
        QJsonObject row;
        for (int i = 0; i < record.count(); ++i) {
            QJsonValue value = sqlValueToJson(query.value(i));
            // 密码散列不外泄给浏览器
            if (record.fieldName(i) == QLatin1String("password_hash"))
                value = QJsonValue(QStringLiteral("***"));
            row.insert(record.fieldName(i), value);
        }
        rows.append(row);
    }
    if (out)
        *out = rows;
    return true;
}

bool Repository::runReadOnlyQuery(const QString &sql, int limit, QJsonObject *out,
                                  QString *error) const
{
    QString trimmed = sql.trimmed();
    while (trimmed.endsWith(QLatin1Char(';')))
        trimmed.chop(1);
    if (trimmed.isEmpty()) {
        setError(error, QStringLiteral("SQL 不能为空"));
        return false;
    }
    if (trimmed.contains(QLatin1Char(';'))) {
        setError(error, QStringLiteral("只允许执行单条语句"));
        return false;
    }
    const QString head = trimmed.left(16).toUpper();
    const bool allowed = head.startsWith(QLatin1String("SELECT"))
        || head.startsWith(QLatin1String("WITH"))
        || head.startsWith(QLatin1String("PRAGMA"))
        || head.startsWith(QLatin1String("EXPLAIN"));
    if (!allowed) {
        setError(error, QStringLiteral("只允许 SELECT / WITH / PRAGMA / EXPLAIN 查询"));
        return false;
    }

    QSqlQuery query(connection());
    if (!query.exec(trimmed)) {
        setError(error, QStringLiteral("执行失败："), query);
        return false;
    }
    const QSqlRecord record = query.record();
    QJsonArray columns;
    for (int i = 0; i < record.count(); ++i)
        columns.append(record.fieldName(i));

    QJsonArray rows;
    int count = 0;
    while (query.next() && count < limit) {
        QJsonArray row;
        for (int i = 0; i < record.count(); ++i)
            row.append(sqlValueToJson(query.value(i)));
        rows.append(row);
        ++count;
    }

    QJsonObject result;
    result.insert(QStringLiteral("columns"), columns);
    result.insert(QStringLiteral("rows"), rows);
    result.insert(QStringLiteral("returned"), count);
    result.insert(QStringLiteral("truncated"), count >= limit);
    if (out)
        *out = result;
    return true;
}


} // namespace ov
