// ============================================================
// auth/api_key.h
// 职责：鉴权与会话：口令哈希、令牌签发/校验、登录频控
// 约定：口令只存哈希；令牌不落日志
// ============================================================
#pragma once

// ============================================================
// 机器凭证（API Key）：给微信群 Bot、WPS 同步等非人类调用方用。
// 设计要点：库里只存 SHA-256 哈希，明文只在创建时返回一次。
// ============================================================

#include <QString>
#include <QStringList>

namespace ov::auth {

/// 生成新凭证：ov_ + 48 位十六进制（24 字节随机）。
QString generateApiKey();

/// 明文 → SHA-256 十六进制（入库比对用）。
QString hashApiKey(const QString &plainKey);

/// "checkin:write,report:read" → QStringList。
QStringList parseScopes(const QString &scopes);

/// 是否具备某个 scope；"*" 视为全权。
bool hasScope(const QString &scopes, const QString &required);

} // namespace ov::auth
