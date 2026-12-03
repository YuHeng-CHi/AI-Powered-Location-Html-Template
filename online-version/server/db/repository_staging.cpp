// ============================================================
// db/repository_staging.cpp
// 职责：仓储实现：staging 的读写 SQL
// 约定：所有用户输入走 addBindValue；动态表名/列名必须先过白名单再 quoteIdentifier
// ============================================================
#include "db/repository.h"

#include "db/database.h"

#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>

namespace ov {

namespace {

void setError(QString *error, const QString &prefix, const QSqlQuery &query)
{
    if (error)
        *error = prefix + query.lastError().text();
}


StagingRow readStaging(const QSqlQuery &query)
{
    StagingRow row;
    row.id = query.value(0).toLongLong();
    row.person = query.value(1).toString();
    row.studentNo = query.value(2).toString();
    row.studentId = query.value(3).toLongLong();
    row.status = query.value(4).toString();
    row.note = query.value(5).toString();
    row.outcome = query.value(6).toString();
    row.message = query.value(7).toString();
    row.rawJson = query.value(8).toString();
    row.pushedAt = query.value(9).toString();
    row.sessionId = query.value(10).toLongLong();
    row.archivedAt = query.value(11).toString();
    row.aid = query.value(12).toString();
    row.editCount = query.value(13).toInt();
    // form_id 用于「按表单筛选暂存池」；老数据可能为 0（未归属）
    if (query.record().indexOf(QStringLiteral("form_id")) >= 0)
        row.formId = query.value(QStringLiteral("form_id")).toLongLong();
    return row;
}

const char *kStagingColumns =
    "id, person, student_no, student_id, status, note, outcome, message, raw_json, "
    "pushed_at, session_id, archived_at, aid, edit_count, form_id";

} // namespace

bool Repository::insertStaging(const StagingRow &row, qint64 *newId, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "INSERT INTO wps_staging (person, student_no, student_id, status, note, outcome, "
        "message, raw_json, pushed_at, aid) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    // QString 为空且未赋值时是 null，会绑成 SQL NULL，与 NOT NULL 冲突
    const auto text = [](const QString &value) {
        return value.isNull() ? QString::fromLatin1("") : value;
    };
    query.addBindValue(text(row.person));
    query.addBindValue(text(row.studentNo));
    query.addBindValue(row.studentId);
    query.addBindValue(text(row.status));
    query.addBindValue(text(row.note));
    query.addBindValue(text(row.outcome));
    query.addBindValue(text(row.message));
    query.addBindValue(text(row.rawJson));
    query.addBindValue(text(row.pushedAt));
    query.addBindValue(text(row.aid));
    if (!query.exec()) {
        setError(error, QStringLiteral("写入暂存失败："), query);
        return false;
    }
    if (newId)
        *newId = query.lastInsertId().toLongLong();
    return true;
}

bool Repository::listStaging(int limit, bool onlyUnarchived, QVector<StagingRow> *out,
                             QString *error) const
{
    if (!out)
        return false;
    out->clear();
    QSqlQuery query(connection());
    QString sql = QStringLiteral("SELECT %1 FROM wps_staging")
                      .arg(QString::fromLatin1(kStagingColumns));
    if (onlyUnarchived)
        sql += QStringLiteral(" WHERE archived_at = ''");
    sql += QStringLiteral(" ORDER BY id DESC LIMIT ?");
    query.prepare(sql);
    query.addBindValue(limit > 0 ? limit : 200);
    if (!query.exec()) {
        setError(error, QStringLiteral("读取暂存失败："), query);
        return false;
    }
    while (query.next())
        out->append(readStaging(query));
    return true;
}

bool Repository::stagingById(qint64 id, StagingRow *out, QString *error) const
{
    if (!out)
        return false;
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("SELECT %1 FROM wps_staging WHERE id = ?")
                      .arg(QString::fromLatin1(kStagingColumns)));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("读取暂存记录失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    *out = readStaging(query);
    return true;
}

bool Repository::stagingByAid(const QString &aid, StagingRow *out, QString *error) const
{
    if (!out || aid.trimmed().isEmpty())
        return false;
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("SELECT %1 FROM wps_staging WHERE aid = ? ORDER BY id DESC LIMIT 1")
                      .arg(QString::fromLatin1(kStagingColumns)));
    query.addBindValue(aid.trimmed());
    if (!query.exec()) {
        setError(error, QStringLiteral("按答卷号查询失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    *out = readStaging(query);
    return true;
}

bool Repository::updateStagingAnswer(qint64 id, const QString &person, const QString &studentNo,
                                     qint64 studentId, const QString &status, const QString &note,
                                     const QString &outcome, const QString &message,
                                     const QString &rawJson, const QString &pushedAt,
                                     QString *error)
{
    const auto text = [](const QString &value) {
        return value.isNull() ? QString::fromLatin1("") : value;
    };
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "UPDATE wps_staging SET person = ?, student_no = ?, student_id = ?, status = ?, "
        "note = ?, outcome = ?, message = ?, raw_json = ?, pushed_at = ?, "
        "edit_count = edit_count + 1 WHERE id = ?"));
    query.addBindValue(text(person));
    query.addBindValue(text(studentNo));
    query.addBindValue(studentId);
    query.addBindValue(text(status));
    query.addBindValue(text(note));
    query.addBindValue(text(outcome));
    query.addBindValue(text(message));
    query.addBindValue(text(rawJson));
    query.addBindValue(text(pushedAt));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("更新暂存记录失败："), query);
        return false;
    }
    return true;
}

bool Repository::updateStagingStudent(qint64 id, const QString &studentNo, qint64 studentId,
                                      const QString &studentName, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "UPDATE wps_staging SET student_no = ?, student_id = ?, outcome = 'staged', "
        "message = '' WHERE id = ?"));
    query.addBindValue(studentNo.isNull() ? QString::fromLatin1("") : studentNo);
    query.addBindValue(studentId);
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("修正暂存记录失败："), query);
        return false;
    }
    Q_UNUSED(studentName);
    return true;
}

QString Repository::latestAcceptedCheckinKeyFor(qint64 sessionId, qint64 studentId,
                                                QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "SELECT idempotency_key FROM checkin_events "
        "WHERE session_id = ? AND student_id = ? AND result = 'accepted' ORDER BY id DESC LIMIT 1"));
    query.addBindValue(sessionId);
    query.addBindValue(studentId);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询最近一次签到失败："), query);
        return {};
    }
    return query.next() ? query.value(0).toString() : QString();
}

bool Repository::setStagingMessage(qint64 id, const QString &message, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("UPDATE wps_staging SET message = ? WHERE id = ?"));
    query.addBindValue(message.isNull() ? QString::fromLatin1("") : message);
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("更新暂存提示失败："), query);
        return false;
    }
    return true;
}

bool Repository::deleteStaging(qint64 id, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("DELETE FROM wps_staging WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("删除暂存记录失败："), query);
        return false;
    }
    return true;
}

int Repository::clearStagingPending(qint64 formId, QString *error)
{
    QSqlQuery query(connection());
    if (formId > 0) {
        query.prepare(QStringLiteral(
            "DELETE FROM wps_staging WHERE archived_at = '' AND form_id = ?"));
        query.addBindValue(formId);
    } else {
        query.prepare(QStringLiteral("DELETE FROM wps_staging WHERE archived_at = ''"));
    }
    if (!query.exec()) {
        setError(error, QStringLiteral("清空暂存失败："), query);
        return 0;
    }
    return query.numRowsAffected() > 0 ? query.numRowsAffected() : 0;
}

int Repository::deleteStaleFreeStaging(int ttlMinutes, QString *error)
{
    const QString cutoff = QDateTime::currentDateTime()
                               .addSecs(-60 * qMax(1, ttlMinutes))
                               .toString(Qt::ISODate);
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "DELETE FROM wps_staging WHERE archived_at = '' AND pushed_at < ? "
        "AND (form_id = 0 OR form_id IN "
        "(SELECT id FROM wps_forms WHERE target_session_id = 0))"));
    query.addBindValue(cutoff);
    if (!query.exec()) {
        setError(error, QStringLiteral("清理过期暂存失败："), query);
        return 0;
    }
    return query.numRowsAffected() > 0 ? query.numRowsAffected() : 0;
}

bool Repository::latestStagingPush(QDateTime *out, bool *found, QString *error) const
{
    if (found)
        *found = false;
    QSqlQuery query(connection());
    if (!query.exec(QStringLiteral("SELECT MAX(pushed_at) FROM wps_staging"))) {
        setError(error, QStringLiteral("读取暂存时间失败："), query);
        return false;
    }
    if (!query.next())
        return true;
    const QString latest = query.value(0).toString();
    const QDateTime parsed = QDateTime::fromString(latest, Qt::ISODate);
    if (parsed.isValid()) {
        if (out)
            *out = parsed;
        if (found)
            *found = true;
    }
    return true;
}

bool Repository::markStagingArchived(const QVector<qint64> &ids, qint64 sessionId,
                                     QString *error)
{
    const QString stamp = QDateTime::currentDateTime().toString(Qt::ISODate);
    QSqlQuery query(connection());
    if (ids.isEmpty()) {
        query.prepare(QStringLiteral(
            "UPDATE wps_staging SET session_id = ?, archived_at = ? WHERE archived_at = ''"));
        query.addBindValue(sessionId);
        query.addBindValue(stamp);
    } else {
        QStringList placeholders;
        for (int i = 0; i < ids.size(); ++i)
            placeholders << QStringLiteral("?");
        query.prepare(QStringLiteral(
                          "UPDATE wps_staging SET session_id = ?, archived_at = ? "
                          "WHERE id IN (%1)")
                          .arg(placeholders.join(QStringLiteral(","))));
        query.addBindValue(sessionId);
        query.addBindValue(stamp);
        for (qint64 id : ids)
            query.addBindValue(id);
    }
    if (!query.exec()) {
        setError(error, QStringLiteral("标记归档失败："), query);
        return false;
    }
    return true;
}

bool Repository::pruneStaging(int keep, QString *error)
{
    if (keep <= 0)
        keep = 300;
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "DELETE FROM wps_staging WHERE archived_at <> '' AND id NOT IN "
        "(SELECT id FROM wps_staging WHERE archived_at <> '' ORDER BY id DESC LIMIT ?)"));
    query.addBindValue(keep);
    if (!query.exec()) {
        setError(error, QStringLiteral("清理暂存失败："), query);
        return false;
    }
    return true;
}

} // namespace ov
