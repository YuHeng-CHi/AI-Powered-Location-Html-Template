// ============================================================
// service/integration_service.h
// 职责：业务用例层：编排仓储与外部集成，承接 api 层调用
// 约定：入参做校验，失败返回领域结果/错误信息，不抛异常跨越层
// ============================================================
#pragma once

// ============================================================
// 集成出箱（Outbox）：业务层只把"要通知外部"的事件丢进表里，
// 由 worker（未来的 WPS 推送 / 微信群回执）异步消费。
// 好处：回调接口可以立即 200 返回，不被外部服务拖慢或拖垮。
// ============================================================

#include "domain/models.h"

#include <QJsonObject>
#include <QString>
#include <QVector>

namespace ov {

class Repository;

class IntegrationService
{
public:
    /// 常用 topic，避免各处手写字符串。
    static QString topicAttendanceChanged();
    static QString topicCheckinRejected();
    static QString topicWechatReply();

    explicit IntegrationService(Repository &repository);

    bool enqueue(const QString &topic, const QJsonObject &payload, QString *error);
    bool pending(int limit, QVector<OutboxRow> *out, QString *error) const;

private:
    Repository &m_repository;
};

} // namespace ov
