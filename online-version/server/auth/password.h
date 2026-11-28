#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>

namespace ov::auth {

/// PBKDF2-HMAC-SHA256 参数（docs/API.md 第 4 节安全要求）：
/// 16 字节随机盐、120000 次迭代、32 字节输出，十六进制小写存储。
inline constexpr int kPbkdf2Iterations = 120000;
inline constexpr int kSaltBytes = 16;
inline constexpr int kKeyBytes = 32;

/// 密码哈希结果（用于种子数据 / 后续注册）。
struct PasswordDigest
{
    QString saltHex;                          ///< 盐（十六进制）
    QString hashHex;                          ///< PBKDF2 结果（十六进制）
    int iterations = kPbkdf2Iterations;       ///< 迭代次数
};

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
