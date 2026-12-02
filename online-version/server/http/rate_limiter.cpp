// ============================================================
// http/rate_limiter.cpp
// 职责：HTTP 协议层：连接、报文解析、限流、静态文件、响应渲染
// 约定：本层只做协议与限流，不承载业务规则
// ============================================================
#include "http/rate_limiter.h"

#include <QDateTime>
#include <QMutexLocker>

#include <algorithm>

namespace ov {

bool RateLimiter::allow(const QString &key, int limit, int windowSec, int *retryAfter)
{
    if (limit <= 0 || windowSec <= 0)
        return true;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 windowMs = static_cast<qint64>(windowSec) * 1000;

    QMutexLocker locker(&m_mutex);
    Bucket &bucket = m_buckets[key];
    bucket.lastSeen = now;

    // 丢弃窗口外的旧记录
    auto &hits = bucket.hits;
    const auto cutoff = std::lower_bound(hits.begin(), hits.end(), now - windowMs);
    hits.erase(hits.begin(), cutoff);

    if (hits.size() >= limit) {
        if (retryAfter) {
            const qint64 waitMs = (hits.first() + windowMs) - now;
            *retryAfter = static_cast<int>(std::max<qint64>(1, (waitMs + 999) / 1000));
        }
        return false;
    }

    hits.append(now);
    return true;
}

void RateLimiter::prune(qint64 nowMs)
{
    const qint64 now = nowMs > 0 ? nowMs : QDateTime::currentMSecsSinceEpoch();
    QMutexLocker locker(&m_mutex);
    for (auto it = m_buckets.begin(); it != m_buckets.end();) {
        // 10 分钟没动静的 key 直接丢弃
        if (now - it.value().lastSeen > 10 * 60 * 1000)
            it = m_buckets.erase(it);
        else
            ++it;
    }
}

void RateLimiter::clear()
{
    QMutexLocker locker(&m_mutex);
    m_buckets.clear();
}

} // namespace ov
