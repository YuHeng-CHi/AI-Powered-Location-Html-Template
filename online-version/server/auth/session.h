// ============================================================
// auth/session.h
// 职责：鉴权与会话：口令哈希、令牌签发/校验、登录频控
// 约定：口令只存哈希；令牌不落日志
// ============================================================
#pragma once

#include <QDateTime>
#include <QString>
#include <optional>

namespace ov { class Database; }

namespace ov::auth {

/// 已认证用户（对应 docs/API.md 1.3 的 user 对象）。
struct AuthUser
{
    qint64 id = 0;
    QString username;
    QString displayName;
    QString role;
    qint64 studentId = 0; ///< 绑定的学生（0 = 未绑定）
    QString lastLoginAt; ///< ISO-8601，可为空（从未登录）
};

/// 登录校验与 token 会话管理（auth_tokens 表）。
class SessionManager
{
public:
    explicit SessionManager(Database &database);

    /// 校验用户名 + 密码；成功返回用户（不修改 last_login_at）。
    std::optional<AuthUser> authenticate(const QString &username, const QString &password) const;

    /// 按 Bearer token 查用户；token 缺失 / 不存在 / 已过期 → nullopt。
    std::optional<AuthUser> userForToken(const QString &token) const;

    /// 写入 auth_tokens，返回新 token；expiresAt 输出过期时间。失败返回空串。
    QString createToken(const AuthUser &user, bool remember, const QString &userAgent,
                        const QString &ip, QDateTime *expiresAt) const;

    /// 更新 users.last_login_at（登录成功后调用）。
    bool touchLastLogin(qint64 userId, const QString &isoNow) const;

    /// 撤销 token（幂等，token 不存在也算成功）。
    bool revokeToken(const QString &token) const;

    /// 清理已过期 token，返回删除条数。
    int purgeExpiredTokens() const;

    /// token 有效期：记住我 7 天，否则 12 小时。
    static int tokenLifetimeSeconds(bool remember);

private:
    Database &m_database;
};

} // namespace ov::auth
