#pragma once

// ============================================================
// 一次性签到口令（无状态）
//
//   为什么无状态：签到口令 5 分钟就过期，为一个临时值建表、写库、清库
//   不划算，还多一条可能写坏的路径。这里用 HMAC 直接从
//   「场次 ID + 过期时间」派生出 6 位口令，服务端只要重算一遍即可校验：
//
//     口令 = Base32(HMAC-SHA256(secret, "sessionId|expiresAt")) 取前 6 位
//
//   密钥首次使用时随机生成并落盘到 data/.checkin-pass-secret。
//   客户端拿到的是二维码 URL：/checkin.html?s=<场次>&e=<过期时间戳>&k=<口令>，
//   其中 e 和 k 互相绑定，改任何一个都会校验失败。
// ============================================================

#include <QString>

namespace ov::service {

class CheckinPass {
public:
    /// 生成口令（同一 sessionId + expiresAt 结果恒定，便于重放校验）。
    static QString issue(qint64 sessionId, qint64 expiresAtUnix);

    /// 校验口令是否由服务端签发。
    static bool verify(qint64 sessionId, qint64 expiresAtUnix, const QString &code);

    /// 口令格式是否合法（6 位、去混淆字符集）。
    static bool isWellFormed(const QString &code);
};

} // namespace ov::service
