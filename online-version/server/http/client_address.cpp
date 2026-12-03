// ============================================================
// http/client_address.cpp
// 职责：HTTP 协议层：识别真实客户端地址（可信代理判定）
// 约定：转发头只有来自可信代理时才采信；直连请求一律以 socket 对端为准
// ============================================================
#include "client_address.h"

#include <QHostAddress>
#include <QStringList>

namespace ov::http {

namespace {

/// 去掉空白、方括号与 "ip:port" 后缀，统一小写。
QString normalize(const QString &raw)
{
    QString text = raw.trimmed();
    if (text.isEmpty())
        return {};
    if (text.startsWith(QLatin1Char('['))) {
        const int close = text.indexOf(QLatin1Char(']'));
        if (close > 0)
            text = text.mid(1, close - 1);
    } else {
        // IPv4 可能带端口（X-Real-IP 偶尔写成 1.2.3.4:5678）；IPv6 有多个冒号，不动。
        const int colon = text.indexOf(QLatin1Char(':'));
        if (colon > 0 && text.lastIndexOf(QLatin1Char(':')) == colon)
            text = text.left(colon);
    }
    text = text.trimmed().toLower();
    // IPv4-mapped IPv6（::ffff:127.0.0.1）按 IPv4 处理，便于和配置里的写法对上
    if (text.startsWith(QLatin1String("::ffff:")) && text.contains(QLatin1Char('.')))
        text = text.mid(7);
    return text;
}

bool ipv4ToUint(const QString &text, quint32 *out)
{
    const QStringList parts = text.split(QLatin1Char('.'));
    if (parts.size() != 4)
        return false;
    quint32 value = 0;
    for (const QString &part : parts) {
        if (part.isEmpty() || part.size() > 3)
            return false;
        bool ok = false;
        const int octet = part.toInt(&ok);
        if (!ok || octet < 0 || octet > 255)
            return false;
        value = (value << 8) | static_cast<quint32>(octet);
    }
    if (out)
        *out = value;
    return true;
}

bool sameAddress(const QString &left, const QString &right)
{
    QHostAddress a(left);
    QHostAddress b(right);
    if (a.isNull() || b.isNull())
        return left.compare(right, Qt::CaseInsensitive) == 0;
    return a.isEqual(b, QHostAddress::TolerantConversion);
}

bool matchRule(const QString &address, const QString &rule)
{
    const int slash = rule.indexOf(QLatin1Char('/'));
    if (slash <= 0)
        return sameAddress(address, rule);

    quint32 network = 0;
    quint32 candidate = 0;
    if (!ipv4ToUint(rule.left(slash).trimmed(), &network))
        return false;
    if (!ipv4ToUint(address, &candidate))
        return false;

    bool ok = false;
    const int bits = rule.mid(slash + 1).trimmed().toInt(&ok);
    if (!ok || bits < 0 || bits > 32)
        return false;
    if (bits == 0)
        return true;
    const quint32 mask = 0xFFFFFFFFu << (32 - bits);
    return (candidate & mask) == (network & mask);
}

} // namespace

QStringList parseTrustedProxies(const QString &text)
{
    QStringList list;
    const QStringList parts = text.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString rule = normalize(part);
        if (!rule.isEmpty())
            list.append(rule);
    }
    return list;
}

bool isTrustedProxy(const QString &address, const QStringList &trusted)
{
    const QString candidate = normalize(address);
    if (candidate.isEmpty())
        return false;
    for (const QString &rule : trusted) {
        if (matchRule(candidate, normalize(rule)))
            return true;
    }
    return false;
}

QString clientAddress(const QString &peer, const QString &forwardedFor, const QString &realIp,
                      const QStringList &trusted, bool *usedForwarded)
{
    if (usedForwarded)
        *usedForwarded = false;

    const QString peerAddress = normalize(peer);
    // 直连（对端不是可信代理）：转发头一律不采信，否则客户端可以随便换限流身份
    if (peerAddress.isEmpty() || !isTrustedProxy(peerAddress, trusted))
        return peerAddress;

    QStringList chain;
    for (const QString &part : forwardedFor.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString hop = normalize(part);
        if (!hop.isEmpty())
            chain.append(hop);
    }
    if (chain.isEmpty()) {
        const QString real = normalize(realIp);
        if (!real.isEmpty())
            chain.append(real);
    }
    if (chain.isEmpty())
        return peerAddress;

    // 从右往左跳过可信代理：最右边的不可信跳就是真实客户端
    QString candidate = peerAddress;
    while (!chain.isEmpty()) {
        candidate = chain.takeLast();
        if (!isTrustedProxy(candidate, trusted)) {
            if (usedForwarded)
                *usedForwarded = true;
            return candidate;
        }
    }
    // 整条链都是可信代理：退化为最左一段（最早的那一跳）
    if (usedForwarded)
        *usedForwarded = true;
    return candidate.isEmpty() ? peerAddress : candidate;
}

} // namespace ov::http
