// ============================================================
// db/repository_report.cpp
// 职责：仓储实现：report 的读写 SQL
// 约定：所有用户输入走 addBindValue；动态表名/列名必须先过白名单再 quoteIdentifier
// ============================================================
#include "repository.h"
#include "repository_detail.h"

#include "auth/password.h"
#include "db/database.h"

#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace ov {

using namespace detail;

namespace {

/// 请假名单（按学号排序）。
bool loadLeaveNames(const QSqlDatabase &db, qint64 sessionId, QStringList *out, QString *error)
{
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT st.name FROM attendance_records a JOIN students st ON st.id = a.student_id "
        "WHERE a.session_id = ? AND a.status = 'leave' ORDER BY st.student_no ASC"));
    query.addBindValue(sessionId);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询请假名单失败："), query);
        return false;
    }
    QStringList names;
    while (query.next())
        names.append(query.value(0).toString());
    if (out)
        *out = names;
    return true;
}

/// 特殊情况名单：带上考勤备注，「特殊情况」光看名字说明不了什么。
bool loadSpecialCases(const QSqlDatabase &db, qint64 sessionId,
                      QVector<SpecialCaseRow> *out, QString *error)
{
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT st.name, COALESCE(a.note, '') FROM attendance_records a "
        "JOIN students st ON st.id = a.student_id "
        "WHERE a.session_id = ? AND a.status = 'special' ORDER BY st.student_no ASC"));
    query.addBindValue(sessionId);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询特殊情况名单失败："), query);
        return false;
    }
    QVector<SpecialCaseRow> rows;
    while (query.next()) {
        SpecialCaseRow row;
        row.name = query.value(0).toString();
        row.note = query.value(1).toString();
        rows.append(row);
    }
    if (out)
        *out = rows;
    return true;
}

} // namespace

// ============================================================
// 报表投影：把明细聚合成"人看的报表"所需的形状。
// 这些 SQL 只在这里出现；service/report_service 负责拼装与文案。
// ============================================================

bool Repository::reportCounts(int *totalSessions, int *totalStudents, QString *error) const
{
    QSqlQuery query(connection());
    if (!query.exec(QStringLiteral("SELECT COUNT(*) FROM checkin_sessions")) || !query.next()) {
        setError(error, query.lastError().text());
        return false;
    }
    *totalSessions = query.value(0).toInt();
    if (!query.exec(QStringLiteral("SELECT COUNT(*) FROM students")) || !query.next()) {
        setError(error, query.lastError().text());
        return false;
    }
    *totalStudents = query.value(0).toInt();
    return true;
}

bool Repository::reportSessions(QVector<SessionRow> *out, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QString::fromUtf8("SELECT ") + QString::fromLatin1(kSessionColumns)
                  + QString::fromUtf8(" FROM checkin_sessions ORDER BY date ASC, id ASC"));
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

bool Repository::reportStudents(int totalSessions, QVector<ReportStudentRow> *out,
                                QString *error) const
{
    QSqlQuery query(connection());
    if (!query.exec(QStringLiteral(
            "SELECT st.id, st.student_no, st.name, "
            "  COALESCE(SUM(CASE WHEN a.status IN ('present','late','early') THEN 1 ELSE 0 END), 0) "
            "    AS checkins, "
            "  COALESCE(SUM(CASE WHEN a.status = 'late' THEN 1 ELSE 0 END), 0) AS late_count, "
            "  COALESCE(SUM(CASE WHEN a.status = 'leave' THEN 1 ELSE 0 END), 0) AS leave_count, "
            "  COALESCE(SUM(CASE WHEN a.status = 'special' THEN 1 ELSE 0 END), 0) AS special_count, "
            "  (SELECT COUNT(*) FROM attendance_records a2 "
            "     WHERE a2.student_id = st.id "
            "       AND a2.session_id > COALESCE(("
            "           SELECT MAX(a3.session_id) FROM attendance_records a3 "
            "            WHERE a3.student_id = st.id AND a3.status IN ('absent','leave')), 0)) "
            "    AS streak, "
            "  (SELECT a4.status FROM attendance_records a4 "
            "     JOIN checkin_sessions cs ON cs.id = a4.session_id "
            "    WHERE a4.student_id = st.id ORDER BY cs.date DESC, cs.id DESC LIMIT 1) "
            "    AS latest_status "
            "FROM students st LEFT JOIN attendance_records a ON a.student_id = st.id "
            "GROUP BY st.id, st.student_no, st.name "
            "ORDER BY checkins DESC, st.student_no ASC"))) {
        setError(error, QStringLiteral("查询学生汇总失败："), query);
        return false;
    }

    QVector<ReportStudentRow> rows;
    while (query.next()) {
        ReportStudentRow row;
        row.id = query.value(0).toLongLong();
        row.studentNo = query.value(1).toString();
        row.name = query.value(2).toString();
        row.checkins = query.value(3).toInt();
        row.late = query.value(4).toInt();
        // 出勤率分母剔除该学生的请假与特殊情况场次（与场次口径一致）
        const int leaveCount = query.value(5).toInt();
        const int specialCount = query.value(6).toInt();
        const int denominator = totalSessions - leaveCount - specialCount;
        row.rate = denominator > 0 ? rules::roundOne(row.checkins * 100.0 / denominator) : 0.0;
        row.streak = query.value(7).toInt();
        row.status = rules::statusForRate(row.rate);
        row.onLeave = query.value(8).toString() == QLatin1String("leave");
        rows.append(row);
    }
    if (out)
        *out = rows;
    return true;
}

bool Repository::reportLatest(SessionRow *session, bool *found, QVector<SessionSeatRow> *seats,
                              QStringList *leaveNames, QVector<SpecialCaseRow> *specialCases,
                              QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QString::fromUtf8("SELECT ") + QString::fromLatin1(kSessionColumns)
                  + QString::fromUtf8(" FROM checkin_sessions ORDER BY date DESC, id DESC LIMIT 1"));
    if (!query.exec()) {
        setError(error, QStringLiteral("查询最新场次失败："), query);
        return false;
    }
    if (!query.next()) {
        if (found)
            *found = false;
        return true;
    }
    if (found)
        *found = true;
    const SessionRow row = readSession(query);
    if (session)
        *session = row;

    if (seats) {
        QSqlQuery seatQuery(connection());
        seatQuery.prepare(QStringLiteral(
            "SELECT st.name, ss.col, ss.row, ss.note "
            "FROM session_seats ss JOIN students st ON st.id = ss.student_id "
            "WHERE ss.session_id = ? ORDER BY ss.id ASC"));
        seatQuery.addBindValue(row.id);
        if (!seatQuery.exec()) {
            setError(error, QStringLiteral("查询座位失败："), seatQuery);
            return false;
        }
        QVector<SessionSeatRow> list;
        while (seatQuery.next()) {
            SessionSeatRow seat;
            seat.name = seatQuery.value(0).toString();
            seat.col = seatQuery.value(1).toInt();
            seat.row = seatQuery.value(2).toInt();
            seat.note = seatQuery.value(3).toString();
            list.append(seat);
        }
        *seats = list;
    }

    const QSqlDatabase db = connection();
    if (specialCases && !loadSpecialCases(db, row.id, specialCases, error))
        return false;
    if (leaveNames && !loadLeaveNames(db, row.id, leaveNames, error))
        return false;
    return true;
}

bool Repository::sessionReportDetail(qint64 sessionId, SessionRow *session, bool *found,
                                     QStringList *leaveNames,
                                     QVector<SpecialCaseRow> *specialCases, QString *error) const
{
    if (found)
        *found = false;
    if (sessionId <= 0)
        return true;

    QSqlQuery query(connection());
    query.prepare(QString::fromUtf8("SELECT ") + QString::fromLatin1(kSessionColumns)
                  + QString::fromUtf8(" FROM checkin_sessions WHERE id = ?"));
    query.addBindValue(sessionId);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询场次失败："), query);
        return false;
    }
    if (!query.next())
        return true;
    if (found)
        *found = true;
    if (session)
        *session = readSession(query);

    const QSqlDatabase db = connection();
    if (specialCases && !loadSpecialCases(db, sessionId, specialCases, error))
        return false;
    if (leaveNames && !loadLeaveNames(db, sessionId, leaveNames, error))
        return false;
    return true;
}

QString Repository::teacherDisplayName() const
{
    // v2.2 起没有 teacher 角色：优先用设置里填写的任课教师，其次取管理员显示名
    const QString configured = setting(QStringLiteral("class.teacher"));
    if (!configured.isEmpty())
        return configured;

    QSqlQuery query(connection());
    if (query.exec(QStringLiteral(
            "SELECT display_name FROM users WHERE role = 'admin' ORDER BY id ASC LIMIT 1"))
        && query.next()) {
        const QString name = query.value(0).toString();
        if (!name.isEmpty())
            return name;
    }
    return QStringLiteral("班主任");
}

// ============================================================
// 集成出箱
// ============================================================

bool Repository::enqueueOutbox(const QString &topic, const QJsonObject &payload, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "INSERT INTO integration_outbox (topic, payload, created_at, updated_at) "
        "VALUES (?, ?, ?, ?)"));
    const QString now = auth::currentIsoString();
    query.addBindValue(topic);
    query.addBindValue(QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact)));
    query.addBindValue(now);
    query.addBindValue(now);
    if (!query.exec()) {
        setError(error, QStringLiteral("写入集成出箱失败："), query);
        return false;
    }
    return true;
}

bool Repository::listOutbox(int limit, QVector<OutboxRow> *out, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "SELECT id, topic, payload, status, attempts, last_error, created_at "
        "FROM integration_outbox ORDER BY id DESC LIMIT ?"));
    query.addBindValue(qMax(1, limit));
    if (!query.exec()) {
        setError(error, QStringLiteral("查询集成出箱失败："), query);
        return false;
    }
    QVector<OutboxRow> rows;
    while (query.next()) {
        OutboxRow row;
        row.id = query.value(0).toLongLong();
        row.topic = query.value(1).toString();
        row.payload = query.value(2).toString();
        row.status = query.value(3).toString();
        row.attempts = query.value(4).toInt();
        row.lastError = query.value(5).toString();
        row.createdAt = query.value(6).toString();
        rows.append(row);
    }
    if (out)
        *out = rows;
    return true;
}

} // namespace ov
