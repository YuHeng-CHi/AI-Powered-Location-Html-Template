// ============================================================
// service/checkin_service.h
// 职责：业务用例层：编排仓储与外部集成，承接 api 层调用
// 约定：入参做校验，失败返回领域结果/错误信息，不抛异常跨越层
// ============================================================
#pragma once

// ============================================================
// 签到服务：所有渠道的唯一写入口。
//
//   CheckinService::submit()
//     1) 定位场次 / 学生（含 identities 表解析）
//     2) 幂等（同 key 直接返回首次结果）
//     3) 策略：时间窗 / 地理围栏 / 速度异常 / 不允许降级
//     4) 写考勤明细（自动重算场次统计）
//     5) 落签到事件（接受或拒绝都留痕）
//     6) 投递集成出箱（供 WPS / 微信回执消费）
// ============================================================

#include "domain/checkin.h"

#include <QString>

namespace ov {

class Repository;
class IntegrationService;

class CheckinService
{
public:
    CheckinService(Repository &repository, IntegrationService &integrations);

    /// actor / ip 仅用于审计与事件证据，可为空。
    checkin::Result submit(const checkin::Request &request, const QString &actor,
                           const QString &ip);

    /// 幂等键合成规则（文档 1.3）：channel|session|student|分钟。
    static QString composeIdempotencyKey(const checkin::Request &request, qint64 sessionId,
                                         qint64 studentId, const QDateTime &occurredAt);

private:
    bool resolveSession(const checkin::Request &request, SessionRow *out, QString *reason,
                        QString *error) const;
    bool resolveStudent(const checkin::Request &request, StudentRow *out, QString *reason,
                        QString *error) const;
    /// 时间窗判定；未配置窗口时以 avgTime 为中心前后扩展。
    bool withinWindow(const SessionRow &session, const QDateTime &occurredAt) const;
    /// 地理围栏判定；返回 false 时 reason 为拒绝码。
    bool withinFence(const SessionRow &session, const QJsonObject &evidence, QString *reason,
                     QJsonObject *metrics) const;
    /// 与上一条事件相比速度是否不合理。
    bool plausibleTravel(qint64 studentId, const QJsonObject &evidence,
                         const QDateTime &occurredAt) const;

    Repository &m_repository;
    IntegrationService &m_integrations;
};

} // namespace ov
