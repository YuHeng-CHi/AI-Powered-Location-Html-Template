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
