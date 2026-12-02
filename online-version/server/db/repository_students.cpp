// ============================================================
// db/repository_students.cpp
// 职责：仓储实现：students 的读写 SQL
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
// 学生
// ============================================================

bool Repository::listStudents(const QString &keyword, QVector<StudentRow> *out,
                              QString *error) const
{
    QSqlDatabase database = connection();
    QSqlQuery query(database);
    const QString like = QLatin1Char('%') + keyword.trimmed() + QLatin1Char('%');
    if (!query.prepare(QStringLiteral(
            "SELECT id, student_no, name FROM students "
            "WHERE (? = '' OR name LIKE ? OR student_no LIKE ?) "
            "ORDER BY student_no ASC"))) {
        setError(error, QStringLiteral("准备查询失败："), query);
        return false;
    }
    query.addBindValue(nonNull(keyword.trimmed()));
    query.addBindValue(like);
    query.addBindValue(like);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询学生失败："), query);
        return false;
    }
    QVector<StudentRow> rows;
    while (query.next()) {
        StudentRow row;
        row.id = query.value(0).toLongLong();
        row.studentNo = query.value(1).toString();
        row.name = query.value(2).toString();
        rows.append(row);
    }
    if (out)
        *out = rows;
    return true;
}

bool Repository::studentById(qint64 id, StudentRow *out, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("SELECT id, student_no, name FROM students WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询学生失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    if (out) {
        out->id = query.value(0).toLongLong();
        out->studentNo = query.value(1).toString();
        out->name = query.value(2).toString();
    }
    return true;
}

bool Repository::createStudent(const StudentRow &row, qint64 *newId, QString *error)
{
    if (row.studentNo.trimmed().isEmpty() || row.name.trimmed().isEmpty()) {
        setError(error, QStringLiteral("学号与姓名都不能为空"));
        return false;
    }
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("INSERT INTO students (student_no, name) VALUES (?, ?)"));
    query.addBindValue(row.studentNo.trimmed());
    query.addBindValue(row.name.trimmed());
    if (!query.exec()) {
        setError(error, QStringLiteral("新增学生失败（学号可能重复）："), query);
        return false;
    }
    if (newId)
        *newId = query.lastInsertId().toLongLong();
    return true;
}

bool Repository::updateStudent(const StudentRow &row, QString *error)
{
    if (row.id <= 0) {
        setError(error, QStringLiteral("缺少学生 id"));
        return false;
    }
    if (row.studentNo.trimmed().isEmpty() || row.name.trimmed().isEmpty()) {
        setError(error, QStringLiteral("学号与姓名都不能为空"));
        return false;
    }
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "UPDATE students SET student_no = ?, name = ? WHERE id = ?"));
    query.addBindValue(row.studentNo.trimmed());
    query.addBindValue(row.name.trimmed());
    query.addBindValue(row.id);
    if (!query.exec()) {
        setError(error, QStringLiteral("更新学生失败（学号可能重复）："), query);
        return false;
    }
    return true;
}

bool Repository::deleteStudent(qint64 id, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("DELETE FROM students WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("删除学生失败："), query);
        return false;
    }
    return true;
}


bool Repository::studentByNo(const QString &studentNo, StudentRow *out, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("SELECT id, student_no, name FROM students WHERE student_no = ?"));
    query.addBindValue(studentNo);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询学生失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    if (out) {
        out->id = query.value(0).toLongLong();
        out->studentNo = query.value(1).toString();
        out->name = query.value(2).toString();
    }
    return true;
}

} // namespace ov
