// ============================================================
// db/repository_users.cpp
// 职责：仓储实现：users 的读写 SQL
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
// 用户
// ============================================================

bool Repository::listUsers(QVector<UserRow> *out, QString *error) const
{
    QSqlQuery query(connection());
    if (!query.exec(QStringLiteral(
            "SELECT id, username, display_name, role, student_id, created_at, last_login_at "
            "FROM users ORDER BY id ASC"))) {
        setError(error, QStringLiteral("查询用户失败："), query);
        return false;
    }
    QVector<UserRow> rows;
    while (query.next()) {
        UserRow row;
        row.id = query.value(0).toLongLong();
        row.username = query.value(1).toString();
        row.displayName = query.value(2).toString();
        row.role = query.value(3).toString();
        row.studentId = query.value(4).toLongLong();
        row.createdAt = query.value(5).toString();
        row.lastLoginAt = query.value(6).toString();
        rows.append(row);
    }
    if (out)
        *out = rows;
    return true;
}

bool Repository::userById(qint64 id, UserRow *out, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "SELECT id, username, display_name, role, student_id, created_at, last_login_at "
        "FROM users WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("查询用户失败："), query);
        return false;
    }
    if (!query.next())
        return false;
    if (out) {
        out->id = query.value(0).toLongLong();
        out->username = query.value(1).toString();
        out->displayName = query.value(2).toString();
        out->role = query.value(3).toString();
        out->studentId = query.value(4).toLongLong();
        out->createdAt = query.value(5).toString();
        out->lastLoginAt = query.value(6).toString();
    }
    return true;
}

bool Repository::createUser(const UserRow &row, const QString &password, qint64 *newId,
                            QString *error)
{
    if (row.username.trimmed().isEmpty()) {
        setError(error, QStringLiteral("用户名不能为空"));
        return false;
    }
    if (password.size() < 8) {
        setError(error, QStringLiteral("密码至少 8 位"));
        return false;
    }
    if (!validRoles().contains(row.role)) {
        setError(error, QStringLiteral("角色只能是 admin / student"));
        return false;
    }

    const auth::PasswordDigest digest = auth::hashPassword(password);
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "INSERT INTO users (username, password_hash, salt, iterations, display_name, role, "
        "student_id, created_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(row.username.trimmed());
    query.addBindValue(digest.hashHex);
    query.addBindValue(digest.saltHex);
    query.addBindValue(digest.iterations);
    query.addBindValue(row.displayName.trimmed().isEmpty() ? row.username.trimmed()
                                                           : row.displayName.trimmed());
    query.addBindValue(row.role);
    query.addBindValue(row.studentId > 0 ? QVariant(row.studentId) : QVariant());
    query.addBindValue(auth::currentIsoString());
    if (!query.exec()) {
        setError(error, QStringLiteral("新增用户失败（用户名可能重复）："), query);
        return false;
    }
    if (newId)
        *newId = query.lastInsertId().toLongLong();
    return true;
}

bool Repository::updateUser(const UserRow &row, QString *error)
{
    if (row.id <= 0) {
        setError(error, QStringLiteral("缺少用户 id"));
        return false;
    }
    if (!validRoles().contains(row.role)) {
        setError(error, QStringLiteral("角色只能是 admin / student"));
        return false;
    }
    QSqlQuery query(connection());
    query.prepare(QStringLiteral(
        "UPDATE users SET display_name = ?, role = ?, student_id = ? WHERE id = ?"));
    query.addBindValue(row.displayName.trimmed());
    query.addBindValue(row.role);
    query.addBindValue(row.studentId > 0 ? QVariant(row.studentId) : QVariant());
    query.addBindValue(row.id);
    if (!query.exec()) {
        setError(error, QStringLiteral("更新用户失败："), query);
        return false;
    }
    return true;
}

bool Repository::setUserPassword(qint64 id, const QString &password, QString *error)
{
    if (password.size() < 8) {
        setError(error, QStringLiteral("密码至少 8 位"));
        return false;
    }
    const auth::PasswordDigest digest = auth::hashPassword(password);
    QSqlDatabase database = connection();
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
        "UPDATE users SET password_hash = ?, salt = ?, iterations = ? WHERE id = ?"));
    query.addBindValue(digest.hashHex);
    query.addBindValue(digest.saltHex);
    query.addBindValue(digest.iterations);
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("重置密码失败："), query);
        return false;
    }
    // 改密后强制下线：清掉该用户所有会话 token。
    QSqlQuery revoke(database);
    revoke.prepare(QStringLiteral("DELETE FROM auth_tokens WHERE user_id = ?"));
    revoke.addBindValue(id);
    if (!revoke.exec())
        qWarning() << "repository: failed to revoke tokens for user" << id;
    return true;
}

bool Repository::deleteUser(qint64 id, QString *error)
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("DELETE FROM users WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(error, QStringLiteral("删除用户失败："), query);
        return false;
    }
    return true;
}

int Repository::countRole(const QString &role, QString *error) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("SELECT COUNT(*) FROM users WHERE role = ?"));
    query.addBindValue(role);
    if (!query.exec() || !query.next()) {
        if (error)
            *error = query.lastError().text();
        return 0;
    }
    return query.value(0).toInt();
}


} // namespace ov
