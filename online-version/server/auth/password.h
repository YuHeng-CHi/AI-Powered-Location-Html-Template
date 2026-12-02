// ============================================================
// auth/password.h
// 职责：鉴权与会话：口令哈希、令牌签发/校验、登录频控
// 约定：口令只存哈希；令牌不落日志
// ============================================================
#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>

namespace ov::auth {

/// PBKDF2-HMAC-SHA256 参数。
/// v2.2 起迭代次数从 120000 提升到 240000（OWASP 对 SHA-256 的建议区间取中值，
/// 兼顾校园服务器的登录延迟）。老哈希不受影响：users.iterations 记录各自参数，
/// 登录成功后按需透明重算（见 SessionManager::authenticate）。
inline constexpr int kPbkdf2Iterations = 240000;
inline constexpr int kSaltBytes = 16;
inline constexpr int kKeyBytes = 32;

/// 密码哈希结果（用于种子数据 / 后续注册）。
struct PasswordDigest
{
    QString saltHex;                          ///< 盐（十六进制）
    QString hashHex;                          ///< PBKDF2 结果（十六进制）
    int iterations = kPbkdf2Iterations;       ///< 迭代次数
};

/// 该哈希参数是否低于当前标准（用于登录时透明升级）。
bool needsRehash(int iterations);

/// 生成加密安全随机盐（默认 16 字节）。
QByteArray generateSalt(int bytes = kSaltBytes);

/// 用指定盐计算 PBKDF2-HMAC-SHA256，返回十六进制小写。
QString derivePasswordHash(const QString &password, const QByteArray &salt,
                           int iterations = kPbkdf2Iterations);

/// 对明文密码做加盐哈希（随机盐）。
PasswordDigest hashPassword(const QString &password);

/// 常量时间比较两个字节串，避免计时侧信道。
bool constantTimeEquals(const QByteArray &left, const QByteArray &right);

/// 校验明文密码是否匹配（saltHex / expectedHashHex / iterations 来自 users 表）。
bool verifyPassword(const QString &password, const QString &saltHex,
                    const QString &expectedHashHex, int iterations = kPbkdf2Iterations);

/// 生成 64 位十六进制 token（32 字节随机数，QRandomGenerator::system）。
QString generateToken();

/// 应用统一时区（Asia/Shanghai，输出 +08:00）的当前时间。
QDateTime appNow();

/// 格式化 ISO-8601（带时区偏移），如 2026-11-27T23:30:00+08:00。
QString toIsoString(const QDateTime &dateTime);

/// 当前时间的 ISO-8601 字符串（API 响应用）。
QString currentIsoString();

} // namespace ov::auth
