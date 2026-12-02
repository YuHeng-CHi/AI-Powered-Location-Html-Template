// ============================================================
// db/repository_wpsforms.cpp
// 职责：仓储实现：wpsforms 的读写 SQL
// 约定：所有用户输入走 addBindValue；动态表名/列名必须先过白名单再 quoteIdentifier
// ============================================================
#include "db/repository.h"

#include "db/database.h"

#include <QDateTime>
#include <QSqlError>
#include <QSqlQuery>

namespace ov {

namespace {
void setError(QString *error, const QString &prefix, const QSqlQuery &query)
{
    if (error)
        *error = prefix + query.lastError().text();
}
WpsFormRow readForm(const QSqlQuery &query)
{
    WpsFormRow row;
    row.id = query.value(0).toLongLong();
    row.name = query.value(1).toString();
    row.formId = query.value(2).toString();
    row.token = query.value(3).toString();
    row.targetSessionId = query.value(4).toLongLong();
    row.lastPushAt = query.value(5).toString();
    row.lastBindAt = query.value(6).toString();
    row.createdAt = query.value(7).toString();
    return row;
}
const char *kFormColumns =
    "id, name, form_id, token, target_session_id, last_push_at, last_bind_at, created_at";
} // namespace

bool Repository::listWpsForms(QVector<WpsFormRow> *out, QString *error) const
{
    if (!out)
        return false;
    out->clear();
    QSqlQuery query(connection());
    if (!query.exec(QStringLiteral("SELECT %1 FROM wps_forms ORDER BY id")
                        .arg(QString::fromLatin1(kFormColumns)))) {
        setError(error, QStringLiteral("读取表单列表失败："), query);
        return false;
    }
    while (query.next())
        out->append(readForm(query));
    return true;
}

bool Repository::wpsFormById(qint64 id, WpsFormRow *out, QString *error) const
{
    if (!out)
        return false;
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("SELECT %1 FROM wps_forms WHERE id = ?")
                      .arg(QString::fromLatin1(kFormColumns)));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("读取表单失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    *out = readForm(query);
    return true;
}

bool Repository::wpsFormByToken(const QString &token, WpsFormRow *out, QString *error) const
{
    if (!out || token.trimmed().isEmpty())
        return false;
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("SELECT %1 FROM wps_forms WHERE token = ?")
                      .arg(QString::fromLatin1(kFormColumns)));
    query.addBindValue(token.trimmed());
    if (!query.exec()) {
        setError(error, QStringLiteral("按令牌查表单失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    *out = readForm(query);
    return true;
}

bool Repository::createWpsForm(const QString &name, const QString &token, qint64 *newId,
                               QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "INSERT INTO wps_forms (name, token, created_at) VALUES (?, ?, ?)"));
    query.addBindValue(name.isNull() ? QString::fromLatin1("") : name);
    query.addBindValue(token);
    query.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    if (!query.exec()) {
        setError(error, QStringLiteral("新建表单失败："), query);
        return false;
    }
    if (newId)
        *newId = query.lastInsertId().toLongLong();
    return true;
}

bool Repository::updateWpsForm(qint64 id, const QString &name, qint64 targetSessionId,
                               QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "UPDATE wps_forms SET name = ?, target_session_id = ? WHERE id = ?"));
    query.addBindValue(name.isNull() ? QString::fromLatin1("") : name);
    query.addBindValue(targetSessionId);
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("更新表单失败："), query);
        return false;
    }
    return true;
}

bool Repository::deleteWpsForm(qint64 id, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("DELETE FROM wps_forms WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("删除表单失败："), query);
        return false;
    }
    return true;
}

bool Repository::touchWpsForm(qint64 id, const QString &pushAt, const QString &bindAt,
                              QString *error)
{
    QSqlQuery query(connection());
    if (!pushAt.isEmpty()) {
        query.prepare(QStringLiteral("UPDATE wps_forms SET last_push_at = ? WHERE id = ?"));
        query.addBindValue(pushAt);
        query.addBindValue(id);
    } else {
        query.prepare(QStringLiteral("UPDATE wps_forms SET last_bind_at = ? WHERE id = ?"));
        query.addBindValue(bindAt);
        query.addBindValue(id);
    }
    if (!query.exec()) {
        setError(error, QStringLiteral("更新表单时间失败："), query);
        return false;
    }
    return true;
}

bool Repository::updateStagingFormId(qint64 id, qint64 formId, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("UPDATE wps_staging SET form_id = ? WHERE id = ?"));
    query.addBindValue(formId);
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("更新暂存归属失败："), query);
        return false;
    }
    return true;
}

int Repository::countStagingPending(qint64 formId, QString *error) const
{
    QSqlQuery query(connection());
    if (formId > 0) {
        query.prepare(QStringLiteral(
            "SELECT COUNT(*) FROM wps_staging WHERE archived_at = '' AND form_id = ?"));
        query.addBindValue(formId);
    } else {
        query.prepare(QStringLiteral(
            "SELECT COUNT(*) FROM wps_staging WHERE archived_at = ''"));
    }
    if (!query.exec() || !query.next()) {
        setError(error, QStringLiteral("统计待归档失败："), query);
        return 0;
    }
    return query.value(0).toInt();
}

} // namespace ov
