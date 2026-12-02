#include "checkin_pass.h"

#include "core/runtime.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>

namespace ov::service {

namespace {

// 去掉了 I/O/0/1 这些容易看错的字符，剩 32 个，正好能用一个字节取模
const QString &alphabet()
{
    static const QString value = QStringLiteral("ABCDEFGHJKLMNPQRSTUVWXYZ23456789");
    return value;
}

constexpr int kCodeLength = 6;

QString secretFilePath()
{
    const QString dbPath = ServerRuntime::instance().dbPath();
    if (dbPath.isEmpty())
        return {};
    return QDir(QFileInfo(dbPath).absolutePath())
        .filePath(QStringLiteral(".checkin-pass-secret"));
}

QString loadOrCreateSecret()
{
    const QString path = secretFilePath();
    if (path.isEmpty())
        return QStringLiteral("ov-checkin-pass-fallback");

    QFile file(path);
    if (file.exists() && file.open(QIODevice::ReadOnly)) {
        const QString existing = QString::fromLatin1(file.readAll()).trimmed();
        file.close();
        if (existing.size() >= 32)
            return existing;
    }

    QByteArray raw(32, 0);
    for (int i = 0; i < raw.size(); ++i)
        raw[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
    const QString secret = QString::fromLatin1(raw.toHex());
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(secret.toLatin1());
        file.close();
    }
    return secret;
}

/// 常量时间比较：长度不同直接 false，长度相同按位异或累积
bool constantTimeEquals(const QByteArray &a, const QByteArray &b)
{
    if (a.size() != b.size())
        return false;
    unsigned char diff = 0;
    for (int i = 0; i < a.size(); ++i)
        diff = static_cast<unsigned char>(diff | static_cast<unsigned char>(a.at(i) ^ b.at(i)));
    return diff == 0;
}

QString deriveCode(qint64 sessionId, qint64 expiresAtUnix)
{
    static const QString secret = loadOrCreateSecret();
    const QByteArray payload =
        QStringLiteral("%1|%2").arg(sessionId).arg(expiresAtUnix).toLatin1();
    const QByteArray mac = QMessageAuthenticationCode::hash(
        payload, secret.toLatin1(), QCryptographicHash::Sha256);

    QString code;
    code.reserve(kCodeLength);
    for (int i = 0; i < kCodeLength; ++i)
        code.append(alphabet().at(static_cast<quint8>(mac.at(i)) % alphabet().size()));
    return code;
}

} // namespace

QString CheckinPass::issue(qint64 sessionId, qint64 expiresAtUnix)
{
    return deriveCode(sessionId, expiresAtUnix);
}

bool CheckinPass::verify(qint64 sessionId, qint64 expiresAtUnix, const QString &code)
{
    if (!isWellFormed(code))
        return false;
    const QString expected = deriveCode(sessionId, expiresAtUnix);
    // 常量时间比较，避免通过响应时间猜口令
    return constantTimeEquals(expected.toLatin1(), code.toUpper().toLatin1());
}

bool CheckinPass::isWellFormed(const QString &code)
{
    if (code.size() != kCodeLength)
        return false;
    for (const QChar ch : code) {
        if (!alphabet().contains(ch.toUpper()))
            return false;
    }
    return true;
}

} // namespace ov::service
