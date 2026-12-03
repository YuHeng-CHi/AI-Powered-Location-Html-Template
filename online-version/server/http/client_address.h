// ============================================================
// http/client_address.h
// 职责：HTTP 协议层：识别真实客户端地址（可信代理判定）
// 约定：转发头只有来自可信代理时才采信；直连请求一律以 socket 对端为准
// ============================================================
#pragma once

#include <QString>
#include <QStringList>

namespace ov::http {

/// 把 "127.0.0.1, 10.0.0.0/8" 解析成列表（去空白、去空项）。
QStringList parseTrustedProxies(const QString &text);

/// 判断地址是否命中可信代理列表：精确 IP（含 IPv4-mapped IPv6）或 IPv4 CIDR。
bool isTrustedProxy(const QString &address, const QStringList &trusted);

/// 取用于限流 / 审计的客户端地址。
///
/// 只有 socket 对端本身在 trusted 里时才解析 X-Forwarded-For（其次 X-Real-IP），
/// 并从右往左跳过可信代理，取第一个不可信的跳作为客户端。
/// 直连请求（对端不可信）一律返回 socket 对端地址，伪造的转发头不会生效。
/// usedForwarded 回传这次是否真的采信了转发头。
QString clientAddress(const QString &peer, const QString &forwardedFor, const QString &realIp,
                      const QStringList &trusted, bool *usedForwarded = nullptr);

} // namespace ov::http
