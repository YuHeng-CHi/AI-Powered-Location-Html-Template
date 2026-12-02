// ============================================================
// domain/checkin.cpp
// 职责：领域模型与考勤规则（纯逻辑，不依赖 DB / HTTP）
// 约定：保持无副作用、可单元测试
// ============================================================
#include "checkin.h"

namespace ov::checkin {

QString channelName(Channel channel)
{
    switch (channel) {
    case Channel::Manual: return QStringLiteral("manual");
    case Channel::Wechat: return QStringLiteral("wechat");
    case Channel::Wps: return QStringLiteral("wps");
    case Channel::Geo: return QStringLiteral("geo");
    }
    return QStringLiteral("manual");
}

Channel channelFromName(const QString &name)
{
    const QString key = name.trimmed().toLower();
    if (key == QLatin1String("wechat"))
        return Channel::Wechat;
    if (key == QLatin1String("wps"))
        return Channel::Wps;
    if (key == QLatin1String("geo"))
        return Channel::Geo;
    return Channel::Manual;
}

QStringList channelNames()
{
    return {QStringLiteral("manual"), QStringLiteral("wechat"), QStringLiteral("wps"),
            QStringLiteral("geo")};
}

QString outcomeName(Outcome outcome)
{
    switch (outcome) {
    case Outcome::Accepted: return QStringLiteral("accepted");
    case Outcome::Duplicate: return QStringLiteral("duplicate");
    case Outcome::Rejected: return QStringLiteral("rejected");
    }
    return QStringLiteral("rejected");
}

} // namespace ov::checkin
