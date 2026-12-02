// ============================================================
// db/repository_checkin.cpp
// 职责：仓储实现：checkin 的读写 SQL
// 约定：所有用户输入走 addBindValue；动态表名/列名必须先过白名单再 quoteIdentifier
// ============================================================
#include "repository.h"
#include "repository_detail.h"

#include "auth/password.h"
#include "db/database.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace ov {

using namespace detail;

// ============================================================
// 教室（地理围栏）
// ============================================================

namespace {

ClassroomRow readClassroom(const QSqlQuery &query)
{
    ClassroomRow row;
    row.id = query.value(0).toLongLong();
    row.name = query.value(1).toString();
    row.latitude = query.value(2).toDouble();
    row.longitude = query.value(3).toDouble();
    row.radiusM = query.value(4).toInt();
    row.accuracyLimitM = query.value(5).toInt();
    row.note = query.value(6).toString();
    return row;
}

ApiClientRow readApiClient(const QSqlQuery &query)
{
    ApiClientRow row;
    row.id = query.value(0).toLongLong();
    row.name = query.value(1).toString();
    row.scopes = query.value(2).toString();
    row.boundIp = query.value(3).toString();
    row.revoked = query.value(5).toInt() != 0;
    row.createdAt = query.value(6).toString();
    row.lastUsedAt = query.value(7).toString();
    return row;
}

CheckinEventRow readEvent(const QSqlQuery &query)
{
    CheckinEventRow row;
    row.id = query.value(0).toLongLong();
    row.channel = query.value(1).toString();
    row.sessionId = query.value(2).toLongLong();
    row.studentId = query.value(3).toLongLong();
    row.status = query.value(4).toString();
    row.occurredAt = query.value(5).toString();
    row.receivedAt = query.value(6).toString();
    row.confidence = query.value(7).toDouble();
    row.idempotencyKey = query.value(8).toString();
    row.result = query.value(9).toString();
    row.reason = query.value(10).toString();
    row.evidenceJson = query.value(11).toString();
    return row;
}

const char *kEventColumns =
    "id, channel, session_id, student_id, status, occurred_at, received_at, confidence, "
    "idempotency_key, result, reason, evidence";

} // namespace

bool Repository::listClassrooms(QVector<ClassroomRow> *out, QString *error) const
{
    QSqlQuery query(connection());
    if (!query.exec(QStringLiteral(
            "SELECT id, name, latitude, longitude, radius_m, accuracy_limit_m, note "
            "FROM classrooms ORDER BY name ASC"))) {
        setError(error, QStringLiteral("查询教室失败："), query);
        return false;
    }
    QVector<ClassroomRow> rows;
    while (query.next())
        rows.append(readClassroom(query));
    if (out)
        *out = rows;
    return true;
}

bool Repository::classroomById(qint64 id, ClassroomRow *out, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "SELECT id, name, latitude, longitude, radius_m, accuracy_limit_m, note "
        "FROM classrooms WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询教室失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    if (out)
        *out = readClassroom(query);
    return true;
}

bool Repository::createClassroom(const ClassroomRow &row, qint64 *newId, QString *error)
{
    if (row.name.trimmed().isEmpty()) {
        setError(error, QStringLiteral("教室名称不能为空"));
        return false;
    }
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "INSERT INTO classrooms (name, latitude, longitude, radius_m, accuracy_limit_m, note) "
        "VALUES (?, ?, ?, ?, ?, ?)"));
    query.addBindValue(row.name.trimmed());
    query.addBindValue(row.latitude);
    query.addBindValue(row.longitude);
    query.addBindValue(row.radiusM);
    query.addBindValue(row.accuracyLimitM);
    query.addBindValue(nonNull(row.note));
    if (!query.exec()) {
        setError(error, QStringLiteral("新增教室失败（名称可能重复）："), query);
        return false;
    }
    if (newId)
        *newId = query.lastInsertId().toLongLong();
    return true;
}

bool Repository::updateClassroom(const ClassroomRow &row, QString *error)
{
    if (row.id <= 0) {
        setError(error, QStringLiteral("缺少教室 id"));
        return false;
    }
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "UPDATE classrooms SET name = ?, latitude = ?, longitude = ?, radius_m = ?, "
        "accuracy_limit_m = ?, note = ? WHERE id = ?"));
    query.addBindValue(row.name.trimmed());
    query.addBindValue(row.latitude);
    query.addBindValue(row.longitude);
    query.addBindValue(row.radiusM);
    query.addBindValue(row.accuracyLimitM);
    query.addBindValue(nonNull(row.note));
    query.addBindValue(row.id);
    if (!query.exec()) {
        setError(error, QStringLiteral("更新教室失败："), query);
        return false;
    }
    return true;
}

bool Repository::deleteClassroom(qint64 id, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("DELETE FROM classrooms WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("删除教室失败："), query);
        return false;
    }
    return true;
}

// ============================================================
// 机器凭证
// ============================================================

bool Repository::listApiClients(QVector<ApiClientRow> *out, QString *error) const
{
    QSqlQuery query(connection());
    if (!query.exec(QStringLiteral(
            "SELECT id, name, scopes, bound_ip, key_hash, revoked, created_at, last_used_at "
            "FROM api_clients ORDER BY id ASC"))) {
        setError(error, QStringLiteral("查询机器凭证失败："), query);
        return false;
    }
    QVector<ApiClientRow> rows;
    while (query.next())
        rows.append(readApiClient(query));
    if (out)
        *out = rows;
    return true;
}

bool Repository::apiClientById(qint64 id, ApiClientRow *out, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "SELECT id, name, scopes, bound_ip, key_hash, revoked, created_at, last_used_at "
        "FROM api_clients WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询机器凭证失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    if (out)
        *out = readApiClient(query);
    return true;
}

bool Repository::apiClientByKeyHash(const QString &keyHash, ApiClientRow *out,
                                    QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "SELECT id, name, scopes, bound_ip, key_hash, revoked, created_at, last_used_at "
        "FROM api_clients WHERE key_hash = ? AND revoked = 0"));
    query.addBindValue(keyHash);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询机器凭证失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    if (out)
        *out = readApiClient(query);
    return true;
}

bool Repository::createApiClient(const QString &name, const QString &scopes,
                                 const QString &boundIp, const QString &keyHash, qint64 *newId,
                                 QString *error)
{
    if (name.trimmed().isEmpty() || keyHash.isEmpty()) {
        setError(error, QStringLiteral("名称与 key_hash 不能为空"));
        return false;
    }
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "INSERT INTO api_clients (name, scopes, bound_ip, key_hash, created_at) "
        "VALUES (?, ?, ?, ?, ?)"));
    query.addBindValue(name.trimmed());
    query.addBindValue(nonNull(scopes));
    query.addBindValue(nonNull(boundIp));
    query.addBindValue(keyHash);
    query.addBindValue(auth::currentIsoString());
    if (!query.exec()) {
        setError(error, QStringLiteral("创建机器凭证失败："), query);
        return false;
    }
    if (newId)
        *newId = query.lastInsertId().toLongLong();
    return true;
}

bool Repository::touchApiClient(qint64 id)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("UPDATE api_clients SET last_used_at = ? WHERE id = ?"));
    query.addBindValue(auth::currentIsoString());
    query.addBindValue(id);
    return query.exec();
}

bool Repository::revokeApiClient(qint64 id, bool revoked, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("UPDATE api_clients SET revoked = ? WHERE id = ?"));
    query.addBindValue(revoked ? 1 : 0);
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("更新机器凭证失败："), query);
        return false;
    }
    return true;
}

bool Repository::deleteApiClient(qint64 id, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("DELETE FROM api_clients WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("删除机器凭证失败："), query);
        return false;
    }
    return true;
}

// ============================================================
// 身份绑定
// ============================================================

bool Repository::listIdentities(const QString &channel, QVector<IdentityRow> *out,
                                QString *error) const
{
    QSqlQuery query(connection());
    if (!query.prepare(QStringLiteral(
            "SELECT id, channel, external_id, student_id, created_at FROM identities "
            "WHERE (? = '' OR channel = ?) ORDER BY id DESC"))) {
        setError(error, QStringLiteral("准备查询失败："), query);
        return false;
    }
    // 注意：null QString 会被绑定成 SQL NULL，(? = '') 随即变成 NULL 而过滤掉所有行
    query.addBindValue(nonNull(channel));
    query.addBindValue(nonNull(channel));
    if (!query.exec()) {
        setError(error, QStringLiteral("查询身份绑定失败："), query);
        return false;
    }
    QVector<IdentityRow> rows;
    while (query.next()) {
        IdentityRow row;
        row.id = query.value(0).toLongLong();
        row.channel = query.value(1).toString();
        row.externalId = query.value(2).toString();
        row.studentId = query.value(3).toLongLong();
        row.createdAt = query.value(4).toString();
        rows.append(row);
    }
    if (out)
        *out = rows;
    return true;
}

bool Repository::upsertIdentity(const QString &channel, const QString &externalId,
                                qint64 studentId, qint64 *newId, QString *error)
{
    if (channel.trimmed().isEmpty() || externalId.trimmed().isEmpty() || studentId <= 0) {
        setError(error, QStringLiteral("channel / externalId / studentId 均不能为空"));
        return false;
    }
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "INSERT INTO identities (channel, external_id, student_id, created_at) "
        "VALUES (?, ?, ?, ?) "
        "ON CONFLICT(channel, external_id) DO UPDATE SET student_id = excluded.student_id"));
    query.addBindValue(channel.trimmed());
    query.addBindValue(externalId.trimmed());
    query.addBindValue(studentId);
    query.addBindValue(auth::currentIsoString());
    if (!query.exec()) {
        setError(error, QStringLiteral("保存身份绑定失败："), query);
        return false;
    }
    if (newId)
        *newId = query.lastInsertId().toLongLong();
    return true;
}

bool Repository::deleteIdentity(qint64 id, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("DELETE FROM identities WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("删除身份绑定失败："), query);
        return false;
    }
    return true;
}

qint64 Repository::studentIdForIdentity(const QString &channel, const QString &externalId) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "SELECT student_id FROM identities WHERE channel = ? AND external_id = ?"));
    query.addBindValue(channel);
    query.addBindValue(externalId);
    if (!query.exec() || !query.next())
        return 0;
    return query.value(0).toLongLong();
}

// ============================================================
// 签到事件
// ============================================================

bool Repository::insertCheckinEvent(const CheckinEventRow &row, qint64 *newId, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "INSERT INTO checkin_events (channel, session_id, student_id, status, occurred_at, "
        "received_at, confidence, idempotency_key, result, reason, evidence) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(row.channel);
    query.addBindValue(row.sessionId);
    query.addBindValue(row.studentId);
    query.addBindValue(row.status);
    query.addBindValue(row.occurredAt);
    query.addBindValue(row.receivedAt);
    query.addBindValue(row.confidence);
    query.addBindValue(nonNull(row.idempotencyKey));
    query.addBindValue(row.result);
    query.addBindValue(nonNull(row.reason));
    query.addBindValue(row.evidenceJson.isEmpty() ? QStringLiteral("{}") : row.evidenceJson);
    if (!query.exec()) {
        setError(error, QStringLiteral("写入签到事件失败："), query);
        return false;
    }
    if (newId)
        *newId = query.lastInsertId().toLongLong();
    return true;
}

bool Repository::checkinEventByIdempotencyKey(const QString &key, CheckinEventRow *out,
                                              QString *error) const
{
    if (key.isEmpty())
        return false;
    QSqlQuery query(connection());
    query.prepare(QString::fromUtf8("SELECT ") + QString::fromLatin1(kEventColumns)
                  + QString::fromUtf8(" FROM checkin_events WHERE idempotency_key = ? LIMIT 1"));
    query.addBindValue(key);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询签到事件失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    if (out)
        *out = readEvent(query);
    return true;
}

bool Repository::listCheckinEvents(qint64 sessionId, const QString &channel,
                                   const QString &result, int limit, int offset,
                                   QVector<CheckinEventRow> *out, int *totalCount,
                                   QString *error) const
{
    QString where = QStringLiteral("WHERE (? = 0 OR session_id = ?) "
                                   "AND (? = '' OR channel = ?) "
                                   "AND (? = '' OR result = ?)");
    if (totalCount) {
        QSqlQuery countQuery(connection());
        countQuery.prepare(QStringLiteral("SELECT COUNT(*) FROM checkin_events ") + where);
        countQuery.addBindValue(sessionId);
        countQuery.addBindValue(sessionId);
        countQuery.addBindValue(nonNull(channel));
        countQuery.addBindValue(nonNull(channel));
        countQuery.addBindValue(nonNull(result));
        countQuery.addBindValue(nonNull(result));
        if (countQuery.exec() && countQuery.next())
            *totalCount = countQuery.value(0).toInt();
    }

    QSqlQuery query(connection());
    query.prepare(QString::fromUtf8("SELECT ") + QString::fromLatin1(kEventColumns)
                  + QString::fromUtf8(" FROM checkin_events ") + where
                  + QString::fromUtf8(" ORDER BY id DESC LIMIT ? OFFSET ?"));
    query.addBindValue(sessionId);
    query.addBindValue(sessionId);
    query.addBindValue(nonNull(channel));
    query.addBindValue(nonNull(channel));
    query.addBindValue(nonNull(result));
    query.addBindValue(nonNull(result));
    query.addBindValue(qMax(1, limit));
    query.addBindValue(qMax(0, offset));
    if (!query.exec()) {
        setError(error, QStringLiteral("查询签到事件失败："), query);
        return false;
    }
    QVector<CheckinEventRow> rows;
    while (query.next())
        rows.append(readEvent(query));
    if (out)
        *out = rows;
    return true;
}

bool Repository::latestEventForStudent(qint64 studentId, CheckinEventRow *out, bool *found,
                                       QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QString::fromUtf8("SELECT ") + QString::fromLatin1(kEventColumns)
                  + QString::fromUtf8(" FROM checkin_events WHERE student_id = ? "
                                      "ORDER BY occurred_at DESC, id DESC LIMIT 1"));
    query.addBindValue(studentId);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询签到事件失败："), query);
        return false;
    }
    const bool has = query.next();
    if (found)
        *found = has;
    if (has && out)
        *out = readEvent(query);
    return true;
}

} // namespace ov
