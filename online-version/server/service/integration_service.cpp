// ============================================================
// service/integration_service.cpp
// 职责：业务用例层：编排仓储与外部集成，承接 api 层调用
// 约定：入参做校验，失败返回领域结果/错误信息，不抛异常跨越层
// ============================================================
#include "integration_service.h"

#include "db/repository.h"

#include <QDebug>

namespace ov {

QString IntegrationService::topicAttendanceChanged()
{
    return QStringLiteral("attendance.changed");
}

QString IntegrationService::topicCheckinRejected()
{
    return QStringLiteral("checkin.rejected");
}

QString IntegrationService::topicWechatReply()
{
    return QStringLiteral("wechat.reply");
}

IntegrationService::IntegrationService(Repository &repository)
    : m_repository(repository)
{
}

bool IntegrationService::enqueue(const QString &topic, const QJsonObject &payload, QString *error)
{
    if (!m_repository.enqueueOutbox(topic, payload, error))
        return false;
    // 出箱只记一行日志：不打断主流程，也不会泄露敏感字段
    qInfo().noquote() << QStringLiteral("outbox: 投递 %1").arg(topic);
    return true;
}

bool IntegrationService::pending(int limit, QVector<OutboxRow> *out, QString *error) const
{
    return m_repository.listOutbox(limit, out, error);
}

} // namespace ov
