// ============================================================
// db/repository_import.cpp
// 职责：仓储实现：import 的读写 SQL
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
// 批量导入
// ============================================================

bool Repository::importStudents(const QJsonArray &rows, int *inserted, int *updated,
                                QString *error)
{
    QSqlDatabase database = connection();
    if (!database.transaction()) {
        setError(error, QStringLiteral("无法开启事务"));
        return false;
    }

    int insertCount = 0;
    int updateCount = 0;
    QSqlQuery exists(database);
    exists.prepare(QStringLiteral("SELECT id FROM students WHERE student_no = ?"));
    QSqlQuery upsert(database);
    upsert.prepare(QStringLiteral(
        "INSERT INTO students (student_no, name) VALUES (?, ?) "
        "ON CONFLICT(student_no) DO UPDATE SET name = excluded.name"));

    for (const QJsonValue &value : rows) {
        const QJsonObject row = value.toObject();
        const QString studentNo = row.value(QStringLiteral("studentNo")).toString().trimmed();
        const QString name = row.value(QStringLiteral("name")).toString().trimmed();
        if (studentNo.isEmpty() || name.isEmpty()) {
            database.rollback();
            setError(error, QStringLiteral("导入数据存在空的学号或姓名"));
            return false;
        }
        exists.addBindValue(studentNo);
        bool present = false;
        if (exists.exec() && exists.next())
            present = true;
        exists.finish();
        present ? ++updateCount : ++insertCount;

        upsert.addBindValue(studentNo);
        upsert.addBindValue(name);
        if (!upsert.exec()) {
            database.rollback();
            setError(error, QStringLiteral("导入学生失败："), upsert);
            return false;
        }
        upsert.finish();
    }

    if (!database.commit()) {
        database.rollback();
        setError(error, QStringLiteral("提交导入失败"));
        return false;
    }
    if (inserted)
        *inserted = insertCount;
    if (updated)
        *updated = updateCount;
    return true;
}

bool Repository::redistributeAttendance(qint64 sessionId, const SessionRow &stats, QString *error)
{
    QSqlDatabase database = connection();

    QSqlQuery roster(database);
    if (!roster.exec(QStringLiteral("SELECT id FROM students ORDER BY student_no ASC"))) {
        setError(error, QStringLiteral("读取学生名单失败："), roster);
        return false;
    }
    QVector<qint64> studentIds;
    while (roster.next())
        studentIds.append(roster.value(0).toLongLong());
    if (studentIds.isEmpty()) {
        setError(error, QStringLiteral("没有学生名单，无法生成考勤明细"));
        return false;
    }

    QVector<QString> statuses;
    statuses.reserve(studentIds.size());
    const auto fill = [&statuses, &studentIds](int count, const QString &status) {
        for (int i = 0; i < count && statuses.size() < studentIds.size(); ++i)
            statuses.append(status);
    };
    fill(stats.present, QStringLiteral("present"));
    fill(stats.leave, QStringLiteral("leave"));
    fill(stats.absent, QStringLiteral("absent"));
    fill(stats.late, QStringLiteral("late"));
    fill(stats.early, QStringLiteral("early"));
    while (statuses.size() < studentIds.size())
        statuses.append(QStringLiteral("present"));

    QSqlQuery clear(database);
    clear.prepare(QStringLiteral("DELETE FROM attendance_records WHERE session_id = ?"));
    clear.addBindValue(sessionId);
    if (!clear.exec()) {
        setError(error, QStringLiteral("清空考勤明细失败："), clear);
        return false;
    }

    QSqlQuery insert(database);
    if (!insert.prepare(QStringLiteral(
            "INSERT INTO attendance_records (session_id, student_id, status) VALUES (?, ?, ?)"))) {
        setError(error, QStringLiteral("准备写入考勤明细失败："), insert);
        return false;
    }
    for (int i = 0; i < studentIds.size(); ++i) {
        insert.addBindValue(sessionId);
        insert.addBindValue(studentIds.at(i));
        insert.addBindValue(statuses.at(i));
        if (!insert.exec()) {
            setError(error, QStringLiteral("写入考勤明细失败："), insert);
            return false;
        }
        insert.finish();
    }
    return true;
}

bool Repository::importSessions(const QJsonArray &rows, int *inserted, int *updated,
                                QString *error)
{
    QSqlDatabase database = connection();
    if (!database.transaction()) {
        setError(error, QStringLiteral("无法开启事务"));
        return false;
    }

    int insertCount = 0;
    int updateCount = 0;
    QSqlQuery findExisting(database);
    findExisting.prepare(QStringLiteral("SELECT id FROM checkin_sessions WHERE date = ?"));
    QSqlQuery insert(database);
    insert.prepare(QStringLiteral(
        "INSERT INTO checkin_sessions "
        "(date, course, total, present, late, early, absent, leave_count, rate, avg_time, "
        " weekday, realtime) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));

    for (const QJsonValue &value : rows) {
        if (!value.isObject()) {
            database.rollback();
            setError(error, QStringLiteral("场次数据必须是对象数组"));
            return false;
        }
        const QJsonObject row = value.toObject();
        const QString dateText = row.value(QStringLiteral("date")).toString().trimmed();
        const QDate date = QDate::fromString(dateText, Qt::ISODate);
        if (!date.isValid()) {
            database.rollback();
            setError(error, QStringLiteral("日期格式应为 yyyy-MM-dd：") + dateText);
            return false;
        }
        const QString course = row.value(QStringLiteral("course")).toString().trimmed();
        if (course.isEmpty()) {
            database.rollback();
            setError(error, QStringLiteral("场次缺少课程名称：") + dateText);
            return false;
        }

        SessionRow stats;
        stats.present = jsonInt(row, QStringLiteral("present"));
        stats.late = jsonInt(row, QStringLiteral("late"));
        stats.early = jsonInt(row, QStringLiteral("early"));
        stats.absent = jsonInt(row, QStringLiteral("absent"));
        stats.leave = jsonInt(row, QStringLiteral("leave"));
        stats.special = jsonInt(row, QStringLiteral("special"));
        stats.total = jsonInt(row, QStringLiteral("total"),
                              stats.present + stats.late + stats.early + stats.absent
                                  + stats.leave + stats.special);
        if (stats.total <= 0 || stats.present + stats.late + stats.early + stats.absent
                + stats.leave + stats.special != stats.total) {
            database.rollback();
            setError(error, QStringLiteral("场次统计不自洽（各项之和应等于应到人数）：") + dateText);
            return false;
        }
        {
            const int denominator = stats.total - stats.leave - stats.special;
            stats.rate = denominator > 0 ? roundOne(stats.present * 100.0 / denominator) : 0.0;
        }
        stats.avgTime = nonNull(row.value(QStringLiteral("avgTime")).toString()).trimmed();
        stats.realtime = jsonBool(row, QStringLiteral("realtime"), false);
        stats.date = date.toString(Qt::ISODate);

        findExisting.addBindValue(stats.date);
        bool exists = false;
        qint64 sessionId = 0;
        if (findExisting.exec() && findExisting.next()) {
            exists = true;
            sessionId = findExisting.value(0).toLongLong();
        }
        findExisting.finish();

        if (exists) {
            ++updateCount;
            QSqlQuery update(database);
            update.prepare(QStringLiteral(
                "UPDATE checkin_sessions SET course = ?, total = ?, present = ?, late = ?, "
                "early = ?, absent = ?, leave_count = ?, rate = ?, avg_time = ?, weekday = ?, "
                "realtime = ? WHERE id = ?"));
            update.addBindValue(course);
            update.addBindValue(stats.total);
            update.addBindValue(stats.present);
            update.addBindValue(stats.late);
            update.addBindValue(stats.early);
            update.addBindValue(stats.absent);
            update.addBindValue(stats.leave);
            update.addBindValue(stats.rate);
            update.addBindValue(stats.avgTime);
            update.addBindValue(weekdayFromIsoDate(stats.date));
            update.addBindValue(stats.realtime ? 1 : 0);
            update.addBindValue(sessionId);
            if (!update.exec()) {
                database.rollback();
                setError(error, QStringLiteral("更新场次失败："), update);
                return false;
            }
        } else {
            ++insertCount;
            insert.addBindValue(stats.date);
            insert.addBindValue(course);
            insert.addBindValue(stats.total);
            insert.addBindValue(stats.present);
            insert.addBindValue(stats.late);
            insert.addBindValue(stats.early);
            insert.addBindValue(stats.absent);
            insert.addBindValue(stats.leave);
            insert.addBindValue(stats.rate);
            insert.addBindValue(stats.avgTime);
            insert.addBindValue(weekdayFromIsoDate(stats.date));
            insert.addBindValue(stats.realtime ? 1 : 0);
            if (!insert.exec()) {
                database.rollback();
                setError(error, QStringLiteral("写入场次失败："), insert);
                return false;
            }
            sessionId = insert.lastInsertId().toLongLong();
            insert.finish();
        }

        // 明细必须与统计一致，否则报告页的聚合会与场次卡对不上。
        if (!redistributeAttendance(sessionId, stats, error)) {
            database.rollback();
            return false;
        }
        if (!applySessionStats(sessionId, stats, error)) {
            database.rollback();
            return false;
        }
    }

    if (!database.commit()) {
        database.rollback();
        setError(error, QStringLiteral("提交导入失败"));
        return false;
    }
    if (inserted)
        *inserted = insertCount;
    if (updated)
        *updated = updateCount;
    return true;
}

} // namespace ov

