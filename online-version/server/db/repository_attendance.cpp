// ============================================================
// db/repository_attendance.cpp
// 职责：仓储实现：attendance 的读写 SQL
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
// 考勤
// ============================================================

bool Repository::attendanceForSession(qint64 sessionId, QVector<AttendanceRow> *out,
                                     QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "SELECT st.id, st.student_no, st.name, a.status, COALESCE(a.note, '') "
        "FROM students st "
        "LEFT JOIN attendance_records a ON a.student_id = st.id AND a.session_id = ? "
        "ORDER BY st.student_no ASC"));
    query.addBindValue(sessionId);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询考勤明细失败："), query);
        return false;
    }
    QVector<AttendanceRow> rows;
    while (query.next()) {
        AttendanceRow row;
        row.studentId = query.value(0).toLongLong();
        row.studentNo = query.value(1).toString();
        row.name = query.value(2).toString();
        row.status = query.value(3).toString();
        row.note = query.value(4).toString();
        if (row.status.isEmpty())
            row.status = QStringLiteral("absent");
        rows.append(row);
    }
    if (out)
        *out = rows;
    return true;
}

bool Repository::setAttendanceNote(qint64 sessionId, qint64 studentId, const QString &note,
                                   QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "UPDATE attendance_records SET note = ? WHERE session_id = ? AND student_id = ?"));
    query.addBindValue(note.isNull() ? QString::fromLatin1("") : note);
    query.addBindValue(sessionId);
    query.addBindValue(studentId);
    if (!query.exec()) {
        setError(error, QStringLiteral("写入备注失败："), query);
        return false;
    }
    return true;
}

bool Repository::setAttendance(qint64 sessionId, qint64 studentId, const QString &status,
                               QString *error)
{
    if (!validStatuses().contains(status)) {
        setError(error, QStringLiteral("无效的考勤状态：") + status);
        return false;
    }
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "INSERT INTO attendance_records (session_id, student_id, status) VALUES (?, ?, ?) "
        "ON CONFLICT(session_id, student_id) DO UPDATE SET status = excluded.status"));
    query.addBindValue(sessionId);
    query.addBindValue(studentId);
    query.addBindValue(status);
    if (!query.exec()) {
        setError(error, QStringLiteral("写入考勤失败："), query);
        return false;
    }
    return recomputeSession(sessionId, error);
}

bool Repository::setAttendanceBatch(qint64 sessionId,
                                    const QVector<QPair<qint64, QString>> &updates,
                                    QString *error)
{
    QSqlDatabase database = connection();
    if (!database.transaction()) {
        setError(error, QStringLiteral("无法开启事务"));
        return false;
    }
    QSqlQuery query(database);
    if (!query.prepare(QStringLiteral(
            "INSERT INTO attendance_records (session_id, student_id, status) VALUES (?, ?, ?) "
            "ON CONFLICT(session_id, student_id) DO UPDATE SET status = excluded.status"))) {
        database.rollback();
        setError(error, QStringLiteral("准备写入考勤失败："), query);
        return false;
    }
    for (const auto &update : updates) {
        if (!validStatuses().contains(update.second)) {
            database.rollback();
            setError(error, QStringLiteral("无效的考勤状态：") + update.second);
            return false;
        }
        query.addBindValue(sessionId);
        query.addBindValue(update.first);
        query.addBindValue(update.second);
        if (!query.exec()) {
            database.rollback();
            setError(error, QStringLiteral("批量写入考勤失败："), query);
            return false;
        }
        query.finish();
    }
    if (!database.commit()) {
        database.rollback();
        setError(error, QStringLiteral("提交考勤失败"));
        return false;
    }
    return recomputeSession(sessionId, error);
}


bool Repository::removeAttendance(qint64 sessionId, qint64 studentId, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "DELETE FROM attendance_records WHERE session_id = ? AND student_id = ?"));
    query.addBindValue(sessionId);
    query.addBindValue(studentId);
    if (!query.exec()) {
        setError(error, QStringLiteral("撤销考勤失败："), query);
        return false;
    }
    return recomputeSession(sessionId, error);
}


bool Repository::attendanceOf(qint64 sessionId, qint64 studentId, AttendanceRow *out,
                                QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "SELECT st.id, st.student_no, st.name, a.status "
        "FROM students st "
        "LEFT JOIN attendance_records a ON a.student_id = st.id AND a.session_id = ? "
        "WHERE st.id = ?"));
    query.addBindValue(sessionId);
    query.addBindValue(studentId);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询考勤明细失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    if (out) {
        out->studentId = query.value(0).toLongLong();
        out->studentNo = query.value(1).toString();
        out->name = query.value(2).toString();
        out->status = query.value(3).toString();
        if (out->status.isEmpty())
            out->status = QStringLiteral("absent");
    }
    return true;
}

} // namespace ov
