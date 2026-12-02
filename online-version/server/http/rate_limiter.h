// ============================================================
// http/rate_limiter.h
// 职责：HTTP 协议层：连接、报文解析、限流、静态文件、响应渲染
// 约定：本层只做协议与限流，不承载业务规则
// ============================================================
#pragma once

// ============================================================
// http/rate_limiter.h · 轻量限流（防爆破 / 防刷 / 抗小流量 DDoS）
// ------------------------------------------------------------
// 算法：滑动窗口计数（每个 key 记录窗口内的时间戳），内存占用小，
//       适合单机部署。超出上限返回 false，并给出建议重试秒数。
// key 设计：<客户端 IP>|<桶名>，不同接口类别互不影响。
// ============================================================

#include <QHash>
#include <QMutex>
#include <QString>
#include <QVector>

namespace ov {

class RateLimiter
{
public:
    /// @param limit      窗口内允许的请求数
    /// @param windowSec  窗口长度（秒）
    /// @return true=放行；false=限流，retryAfter 为建议等待秒数
    bool allow(const QString &key, int limit, int windowSec, int *retryAfter = nullptr);

    /// 清理长期不活跃的 key，避免内存无限增长（建议每分钟调用一次）
    void prune(qint64 nowMs = 0);

    /// 供测试重置
    void clear();

private:
    struct Bucket
    {
        QVector<qint64> hits;   ///< 窗口内命中时间戳（毫秒）
        qint64 lastSeen = 0;
    };

    QMutex m_mutex;
    QHash<QString, Bucket> m_buckets;
};

} // namespace ov
