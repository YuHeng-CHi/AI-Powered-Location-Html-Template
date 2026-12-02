// ============================================================
// auth/password.cpp
// 职责：鉴权与会话：口令哈希、令牌签发/校验、登录频控
// 约定：口令只存哈希；令牌不落日志
// ============================================================
#include "password.h"

#include <QCryptographicHash>
#include <QPasswordDigestor>
#include <QRandomGenerator>
#include <QTimeZone>

namespace ov::auth {
namespace {

QString toLowerHex(const QByteArray &bytes)
{
    return QString::fromLatin1(bytes.toHex());
}

QByteArray pbkdf2(const QString &password, const QByteArray &salt, int iterations)
{
    return QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256,
                                              password.toUtf8(), salt,
                                              qMax(1, iterations), kKeyBytes);
}

QByteArray randomBytes(int count)
{
    QByteArray bytes(qMax(1, count), '\0');
    QRandomGenerator *generator = QRandomGenerator::system();
    for (int i = 0; i < bytes.size(); i += 4) {
        const quint32 value = generator->generate();
        for (int j = 0; j < 4 && i + j < bytes.size(); ++j)
            bytes[i + j] = static_cast<char>((value >> (8 * j)) & 0xFFu);
    }
    return bytes;
}

} // namespace

bool needsRehash(int iterations)
{
    return iterations < kPbkdf2Iterations;
}

QByteArray generateSalt(int bytes)
{
    return randomBytes(bytes);
}

QString derivePasswordHash(const QString &password, const QByteArray &salt, int iterations)
{
    return toLowerHex(pbkdf2(password, salt, iterations));
}

PasswordDigest hashPassword(const QString &password)
{
    PasswordDigest digest;
    const QByteArray salt = generateSalt(kSaltBytes);
    digest.saltHex = toLowerHex(salt);
    digest.iterations = kPbkdf2Iterations;
    digest.hashHex = derivePasswordHash(password, salt, digest.iterations);
    return digest;
}

bool constantTimeEquals(const QByteArray &left, const QByteArray &right)
{
    if (left.size() != right.size())
        return false;
    unsigned char difference = 0;
    for (int i = 0; i < left.size(); ++i) {
        difference |= static_cast<unsigned char>(left.at(i))
            ^ static_cast<unsigned char>(right.at(i));
    }
    return difference == 0;
}

bool verifyPassword(const QString &password, const QString &saltHex,
                    const QString &expectedHashHex, int iterations)
{
    const QByteArray salt = QByteArray::fromHex(saltHex.trimmed().toLatin1());
    const QByteArray expected = QByteArray::fromHex(expectedHashHex.trimmed().toLatin1());
    if (salt.isEmpty() || expected.isEmpty())
        return false;
    const QByteArray actual = pbkdf2(password, salt, iterations);
    return constantTimeEquals(actual.toHex(), expected.toHex());
}

QString generateToken()
{
    return toLowerHex(randomBytes(32));
}

QDateTime appNow()
{
    const QDateTime localNow = QDateTime::currentDateTime();
    static const QTimeZone zone(QByteArrayLiteral("Asia/Shanghai"));
    if (zone.isValid())
        return localNow.toTimeZone(zone);
    return localNow;
}

QString toIsoString(const QDateTime &dateTime)
{
    return dateTime.toString(Qt::ISODate);
}

QString currentIsoString()
{
    return toIsoString(appNow());
}

} // namespace ov::auth
