// ============================================================
// auth/api_key.cpp
// 职责：鉴权与会话：口令哈希、令牌签发/校验、登录频控
// 约定：口令只存哈希；令牌不落日志
// ============================================================
#include "api_key.h"

#include <QCryptographicHash>
#include <QRandomGenerator>

namespace ov::auth {

QString generateApiKey()
{
    QByteArray bytes(24, Qt::Uninitialized);
    QRandomGenerator *random = QRandomGenerator::system();
    for (int i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<char>(random->bounded(256));
    return QStringLiteral("ov_") + QString::fromLatin1(bytes.toHex());
}

QString hashApiKey(const QString &plainKey)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(plainKey.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QStringList parseScopes(const QString &scopes)
{
    QStringList result;
    for (const QString &part : scopes.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty())
            result.append(trimmed);
    }
    return result;
}

bool hasScope(const QString &scopes, const QString &required)
{
    const QStringList list = parseScopes(scopes);
    return list.contains(QStringLiteral("*")) || list.contains(required);
}

} // namespace ov::auth
