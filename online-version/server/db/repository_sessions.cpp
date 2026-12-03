// ============================================================
// db/repository_sessions.cpp
// 职责：仓储实现：sessions 的读写 SQL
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
// 场次
// ============================================================

bool Repository::listSessions(int limit, int offset, QVector<SessionRow> *out, int *totalCount,
                              QString *error) const
{
    QSqlDatabase database = connection();
    if (totalCount) {
        QSqlQuery countQuery(database);
        if (countQuery.exec(QStringLiteral("SELECT COUNT(*) FROM checkin_sessions"))
            && countQuery.next()) {
            *totalCount = countQuery.value(0).toInt();
        }
    }

    QSqlQuery query(database);
    query.prepare(QString::fromUtf8("SELECT ") + QString::fromLatin1(kSessionColumns)
                  + QString::fromUtf8(" FROM checkin_sessions ORDER BY date DESC, id DESC "
                                      "LIMIT ? OFFSET ?"));
    query.addBindValue(qMax(1, limit));
    query.addBindValue(qMax(0, offset));
    if (!query.exec()) {
        setError(error, QStringLiteral("查询场次失败："), query);
        return false;
    }
    QVector<SessionRow> rows;
    while (query.next())
        rows.append(readSession(query));
    if (out)
        *out = rows;
    return true;
}

bool Repository::sessionById(qint64 id, SessionRow *out, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QString::fromUtf8("SELECT ") + QString::fromLatin1(kSessionColumns)
                  + QString::fromUtf8(" FROM checkin_sessions WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询场次失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    if (out)
        *out = readSession(query);
    return true;
}

bool Repository::sessionByDate(const QString &isoDate, SessionRow *out, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QString::fromUtf8("SELECT ") + QString::fromLatin1(kSessionColumns)
                  + QString::fromUtf8(" FROM checkin_sessions WHERE date = ?"));
    query.addBindValue(isoDate);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询场次失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    if (out)
        *out = readSession(query);
    return true;
}

bool Repository::latestSession(SessionRow *out, bool *found, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QString::fromUtf8("SELECT ") + QString::fromLatin1(kSessionColumns)
                  + QString::fromUtf8(" FROM checkin_sessions ORDER BY date DESC, id DESC LIMIT 1"));
    if (!query.exec()) {
        setError(error, QStringLiteral("查询最新场次失败："), query);
        return false;
    }
    const bool has = query.next();
    if (found)
        *found = has;
    if (has && out)
        *out = readSession(query);
    return true;
}

bool Repository::createSession(const QString &date, const QString &course, const QString &avgTime,
                               const QString &initialStatus, SessionRow *created, QString *error)
{
    const QDate parsed = QDate::fromString(date.trimmed(), Qt::ISODate);
    if (!parsed.isValid()) {
        setError(error, QStringLiteral("日期格式应为 yyyy-MM-dd"));
        return false;
    }
    if (course.trimmed().isEmpty()) {
        setError(error, QStringLiteral("课程名称不能为空"));
        return false;
    }

    QSqlDatabase database = connection();
    QSqlQuery countQuery(database);
    if (!countQuery.exec(QStringLiteral("SELECT COUNT(*) FROM students")) || !countQuery.next()) {
        setError(error, QStringLiteral("读取学生名单失败："), countQuery);
        return false;
    }
    const int rosterSize = countQuery.value(0).toInt();
    if (rosterSize <= 0) {
        setError(error, QStringLiteral("还没有学生名单，无法新建场次"));
        return false;
    }

    if (!database.transaction()) {
        setError(error, QStringLiteral("无法开启事务"));
        return false;
    }

    // 初始状态：present=默认全勤（课上点名，事后改人）；absent=默认全部未到（按签到回填）
    const QString seedStatus =
        initialStatus == QLatin1String("absent") ? QStringLiteral("absent")
                                                 : QStringLiteral("present");
    const int presentCount = seedStatus == QLatin1String("present") ? rosterSize : 0;
    const int absentCount = seedStatus == QLatin1String("present") ? 0 : rosterSize;
    const int seedRate = rosterSize > 0 ? presentCount * 100 / rosterSize : 0;

    QSqlQuery insert(database);
    insert.prepare(QStringLiteral(
        "INSERT INTO checkin_sessions "
        "(date, course, total, present, late, early, absent, leave_count, rate, avg_time, "
        " weekday, realtime) VALUES (?, ?, ?, ?, 0, 0, ?, 0, ?, ?, ?, 0)"));
    insert.addBindValue(parsed.toString(Qt::ISODate));
    insert.addBindValue(course.trimmed());
    insert.addBindValue(rosterSize);
    insert.addBindValue(presentCount);
    insert.addBindValue(absentCount);
    insert.addBindValue(seedRate);
    insert.addBindValue(nonNull(avgTime.trimmed()));
    insert.addBindValue(weekdayFromIsoDate(parsed.toString(Qt::ISODate)));
    if (!insert.exec()) {
        database.rollback();
        setError(error, QStringLiteral("新建场次失败（该日期可能已存在）："), insert);
        return false;
    }
    const qint64 sessionId = insert.lastInsertId().toLongLong();

    QSqlQuery fill(database);
    fill.prepare(QStringLiteral(
        "INSERT INTO attendance_records (session_id, student_id, status) "
        "SELECT ?, id, ? FROM students"));
    fill.addBindValue(sessionId);
    fill.addBindValue(seedStatus);
    if (!fill.exec()) {
        database.rollback();
        setError(error, QStringLiteral("初始化考勤明细失败："), fill);
        return false;
    }

    if (!database.commit()) {
        database.rollback();
        setError(error, QStringLiteral("提交新场次失败"));
        return false;
    }

    if (created) {
        const bool ok = sessionById(sessionId, created, error);
        if (!ok)
            return false;
    }
    return true;
}

bool Repository::updateSession(const SessionRow &row, QString *error)
{
    if (row.id <= 0) {
        setError(error, QStringLiteral("缺少场次 id"));
        return false;
    }
    const QDate parsed = QDate::fromString(row.date.trimmed(), Qt::ISODate);
    if (!parsed.isValid()) {
        setError(error, QStringLiteral("日期格式应为 yyyy-MM-dd"));
        return false;
    }
    if (row.course.trimmed().isEmpty()) {
        setError(error, QStringLiteral("课程名称不能为空"));
        return false;
    }
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "UPDATE checkin_sessions SET date = ?, course = ?, avg_time = ?, weekday = ?, "
        "realtime = ?, window_start = ?, window_end = ?, classroom_id = ? WHERE id = ?"));
    query.addBindValue(parsed.toString(Qt::ISODate));
    query.addBindValue(row.course.trimmed());
    query.addBindValue(nonNull(row.avgTime.trimmed()));
    query.addBindValue(weekdayFromIsoDate(parsed.toString(Qt::ISODate)));
    query.addBindValue(row.realtime ? 1 : 0);
    // 签到时间窗（HH:mm）与教室：v2.1 引入，用于地理签到与微信群签到的时间判定
    query.addBindValue(nonNull(row.windowStart.trimmed()));
    query.addBindValue(nonNull(row.windowEnd.trimmed()));
    query.addBindValue(row.classroomId);
    query.addBindValue(row.id);
    if (!query.exec()) {
        setError(error, QStringLiteral("更新场次失败（日期可能重复）："), query);
        return false;
    }
    return true;
}

bool Repository::deleteSession(qint64 id, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("DELETE FROM checkin_sessions WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("删除场次失败："), query);
        return false;
    }
    return true;
}

bool Repository::recomputeSession(qint64 id, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "SELECT status, COUNT(*) FROM attendance_records WHERE session_id = ? GROUP BY status"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("统计考勤失败："), query);
        return false;
    }
    SessionRow stats;
    stats.id = id;
    while (query.next()) {
        const QString status = query.value(0).toString();
        const int count = query.value(1).toInt();
        stats.total += count;
        if (status == QLatin1String("present"))
            stats.present = count;
        else if (status == QLatin1String("late"))
            stats.late = count;
        else if (status == QLatin1String("early"))
            stats.early = count;
        else if (status == QLatin1String("absent"))
            stats.absent = count;
        else if (status == QLatin1String("leave"))
            stats.leave = count;
        else if (status == QLatin1String("special"))
            stats.special = count;
    }
    // 分母剔除请假与特殊情况（与 attendance_rules::StatusCounts::rate 口径一致）
    const int denominator = stats.total - stats.leave - stats.special;
    stats.rate = denominator > 0 ? roundOne(stats.present * 100.0 / denominator) : 0.0;
    return applySessionStats(id, stats, error);
}

bool Repository::applySessionStats(qint64 sessionId, const SessionRow &stats, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "UPDATE checkin_sessions SET total = ?, present = ?, late = ?, early = ?, absent = ?, "
        "leave_count = ?, special_count = ?, rate = ? WHERE id = ?"));
    query.addBindValue(stats.total);
    query.addBindValue(stats.present);
    query.addBindValue(stats.late);
    query.addBindValue(stats.early);
    query.addBindValue(stats.absent);
    query.addBindValue(stats.leave);
    query.addBindValue(stats.special);
    query.addBindValue(stats.rate);
    query.addBindValue(sessionId);
    if (!query.exec()) {
        setError(error, QStringLiteral("更新场次统计失败："), query);
        return false;
    }
    return true;
}


// ============================================================
// 座位
// ============================================================

bool Repository::seatsForSession(qint64 sessionId, QJsonArray *out, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "SELECT st.id, st.name, ss.col, ss.row, ss.note "
        "FROM session_seats ss JOIN students st ON st.id = ss.student_id "
        "WHERE ss.session_id = ? ORDER BY ss.id ASC"));
    query.addBindValue(sessionId);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询座位失败："), query);
        return false;
    }
    QJsonArray seats;
    while (query.next()) {
        QJsonObject seat;
        seat.insert(QStringLiteral("studentId"), QJsonValue(query.value(0).toLongLong()));
        seat.insert(QStringLiteral("name"), query.value(1).toString());
        seat.insert(QStringLiteral("col"), query.value(2).toInt());
        seat.insert(QStringLiteral("row"), query.value(3).toInt());
        const QVariant note = query.value(4);
        seat.insert(QStringLiteral("note"),
                    note.isNull() || note.toString().isEmpty() ? QJsonValue(QJsonValue::Null)
                                                               : QJsonValue(note.toString()));
        seats.append(seat);
    }
    if (out)
        *out = seats;
    return true;
}

bool Repository::replaceSeats(qint64 sessionId, const QJsonArray &seats, QString *error)
{
    QSqlDatabase database = connection();
    if (!database.transaction()) {
        setError(error, QStringLiteral("无法开启事务"));
        return false;
    }

    QSqlQuery clear(database);
    clear.prepare(QStringLiteral("DELETE FROM session_seats WHERE session_id = ?"));
    clear.addBindValue(sessionId);
    if (!clear.exec()) {
        database.rollback();
        setError(error, QStringLiteral("清空座位失败："), clear);
        return false;
    }

    QSqlQuery insert(database);
    if (!insert.prepare(QStringLiteral(
            "INSERT INTO session_seats (session_id, student_id, col, row, note) "
            "VALUES (?, ?, ?, ?, ?)"))) {
        database.rollback();
        setError(error, QStringLiteral("准备写入座位失败："), insert);
        return false;
    }

    for (const QJsonValue &value : seats) {
        if (!value.isObject()) {
            database.rollback();
            setError(error, QStringLiteral("座位数据必须是对象数组"));
            return false;
        }
        const QJsonObject seat = value.toObject();
        const qint64 studentId = static_cast<qint64>(
            seat.value(QStringLiteral("studentId")).toDouble());
        const int col = seat.value(QStringLiteral("col")).toInt(-1);
        const int row = seat.value(QStringLiteral("row")).toInt(-1);
        if (studentId <= 0 || col < 0 || col > 3 || row < 1 || row > 6) {
            database.rollback();
            setError(error, QStringLiteral("座位数据非法：学生 id / 列 / 排 超出范围"));
            return false;
        }
        const QJsonValue noteValue = seat.value(QStringLiteral("note"));
        insert.addBindValue(sessionId);
        insert.addBindValue(studentId);
        insert.addBindValue(col);
        insert.addBindValue(row);
        insert.addBindValue(noteValue.isString() && !noteValue.toString().isEmpty()
                                ? QVariant(noteValue.toString())
                                : QVariant());
        if (!insert.exec()) {
            database.rollback();
            setError(error, QStringLiteral("写入座位失败（同一学生可能重复）："), insert);
            return false;
        }
        insert.finish();
    }

    if (!database.commit()) {
        database.rollback();
        setError(error, QStringLiteral("提交座位失败"));
        return false;
    }
    return true;
}


} // namespace ov
