// ============================================================
// auth/session.cpp
// 职责：鉴权与会话：口令哈希、令牌签发/校验、登录频控
// 约定：口令只存哈希；令牌不落日志
// ============================================================
#include "session.h"

#include "auth/password.h"
#include "db/database.h"

#include <QDateTime>
#include <QDebug>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace ov::auth {
namespace {

AuthUser userFromQuery(const QSqlQuery &query, int offset = 0)
{
    AuthUser user;
    user.id = query.value(offset + 0).toLongLong();
    user.username = query.value(offset + 1).toString();
    user.displayName = query.value(offset + 2).toString();
    user.role = query.value(offset + 3).toString();
    user.lastLoginAt = query.value(offset + 4).toString();
    return user;
}

} // namespace

SessionManager::SessionManager(Database &database)
    : m_database(database)
{
}

std::optional<AuthUser> SessionManager::authenticate(const QString &username,
                                                     const QString &password) const
{
    QSqlQuery query(m_database.connection());
    query.prepare(QStringLiteral(
        "SELECT id, username, display_name, role, last_login_at, password_hash, salt, iterations, "
        "student_id FROM users WHERE username = ?"));
    query.addBindValue(username);
    if (!query.exec()) {
        qWarning() << "auth: 查询用户失败：" << query.lastError().text();
        return std::nullopt;
    }
    if (!query.next())
        return std::nullopt;

    AuthUser user = userFromQuery(query);
    user.studentId = query.value(8).toLongLong();
    const QString passwordHash = query.value(5).toString();
    const QString saltHex = query.value(6).toString();
    const int iterations = query.value(7).toInt();
    if (!verifyPassword(password, saltHex, passwordHash, iterations))
        return std::nullopt;

    // 透明升级：老哈希参数偏低时，趁这次明文在手立即重算
    if (auth::needsRehash(iterations)) {
        QSqlQuery upgrade(m_database.connection());
        upgrade.prepare(QStringLiteral(
            "UPDATE users SET password_hash = ?, salt = ?, iterations = ? WHERE id = ?"));
        const PasswordDigest digest = hashPassword(password);
        upgrade.addBindValue(digest.hashHex);
        upgrade.addBindValue(digest.saltHex);
        upgrade.addBindValue(digest.iterations);
        upgrade.addBindValue(user.id);
        if (upgrade.exec()) {
            qInfo().noquote() << "auth: 已升级密码哈希参数 →" << digest.iterations;
        } else {
            qWarning() << "auth: 升级密码哈希失败：" << upgrade.lastError().text();
        }
    }
    return user;
}

std::optional<AuthUser> SessionManager::userForToken(const QString &token) const
{
    if (token.isEmpty())
        return std::nullopt;

    QSqlQuery query(m_database.connection());
    query.prepare(QStringLiteral(
        "SELECT u.id, u.username, u.display_name, u.role, u.last_login_at, t.expires_at, "
        "u.student_id FROM auth_tokens t JOIN users u ON u.id = t.user_id WHERE t.token = ?"));
    query.addBindValue(token);
    if (!query.exec()) {
        qWarning() << "auth: 查询 token 失败：" << query.lastError().text();
        return std::nullopt;
    }
    if (!query.next())
        return std::nullopt;

    const QDateTime expiresAt = QDateTime::fromString(query.value(5).toString(), Qt::ISODate);
    if (!expiresAt.isValid() || expiresAt <= appNow())
        return std::nullopt;

    AuthUser user = userFromQuery(query);
    user.studentId = query.value(6).toLongLong();
    return user;
}

QString SessionManager::createToken(const AuthUser &user, bool remember, const QString &userAgent,
                                    const QString &ip, QDateTime *expiresAt) const
{
    const QDateTime now = appNow();
    const QDateTime expires = now.addSecs(tokenLifetimeSeconds(remember));
    const QString token = generateToken();
    if (token.isEmpty())
        return {};

    QSqlQuery query(m_database.connection());
    // http 层可能未填充 peerAddress、客户端也可能不带 User-Agent，此时绑定值会是 NULL QString，
    // Qt 会把它当作 SQL NULL；用 COALESCE 兜底成空字符串，避免撞上 NOT NULL 约束。
    query.prepare(QStringLiteral(
        "INSERT INTO auth_tokens (token, user_id, created_at, expires_at, user_agent, ip) "
        "VALUES (?, ?, ?, ?, COALESCE(?, ''), COALESCE(?, ''))"));
    query.addBindValue(token);
    query.addBindValue(user.id);
    query.addBindValue(toIsoString(now));
    query.addBindValue(toIsoString(expires));
    query.addBindValue(userAgent.left(255));
    query.addBindValue(ip.left(64));
    if (!query.exec()) {
        qWarning() << "auth: 写入 token 失败：" << query.lastError().text();
        return {};
    }
    if (expiresAt)
        *expiresAt = expires;
    return token;
}

bool SessionManager::touchLastLogin(qint64 userId, const QString &isoNow) const
{
    QSqlQuery query(m_database.connection());
    query.prepare(QStringLiteral("UPDATE users SET last_login_at = ? WHERE id = ?"));
    query.addBindValue(isoNow);
    query.addBindValue(userId);
    if (!query.exec()) {
        qWarning() << "auth: 更新登录时间失败：" << query.lastError().text();
        return false;
    }
    return query.numRowsAffected() > 0;
}

bool SessionManager::revokeToken(const QString &token) const
{
    if (token.isEmpty())
        return false;
    QSqlQuery query(m_database.connection());
    query.prepare(QStringLiteral("DELETE FROM auth_tokens WHERE token = ?"));
    query.addBindValue(token);
    if (!query.exec()) {
        qWarning() << "auth: 删除 token 失败：" << query.lastError().text();
        return false;
    }
    return true;
}

int SessionManager::purgeExpiredTokens() const
{
    QSqlQuery query(m_database.connection());
    query.prepare(QStringLiteral("DELETE FROM auth_tokens WHERE expires_at < ?"));
    query.addBindValue(currentIsoString());
    if (!query.exec())
        return 0;
    return query.numRowsAffected();
}

int SessionManager::tokenLifetimeSeconds(bool remember)
{
    return remember ? 7 * 24 * 60 * 60 : 12 * 60 * 60;
}

} // namespace ov::auth
