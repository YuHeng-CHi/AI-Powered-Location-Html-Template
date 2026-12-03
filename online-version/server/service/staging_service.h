// ============================================================
// service/staging_service.h
// 职责：业务用例层：编排仓储与外部集成，承接 api 层调用
// 约定：入参做校验，失败返回领域结果/错误信息，不抛异常跨越层
// ============================================================
#pragma once

// ============================================================
// WPS 暂存池：推送先进暂存，空闲一段时间后（或老师手动）
// 统一归档到场次。这样一张表单可以连续签到多节课，
// 也不用每节课重新绑定 WPS。
// ============================================================

#include "domain/models.h"

#include <QString>
#include <QVector>

namespace ov {

class Repository;
class CheckinService;

/// 归档被拒绝的一条记录：不标记归档、留在暂存池，原因回传给界面。
struct ArchiveFailure
{
    qint64 id = 0;
    QString studentNo;
    QString reason;
    QString message;
};

class StagingService
{
public:
    StagingService(Repository &repository, CheckinService &checkin);

    /// 推送进来：解析打卡人 -> 落暂存池（不直接写考勤）
    /// aid 是 WPS 答卷 id；同一 aid 再次推送 = 学生修改了答卷，原地更新
    bool stage(const QString &aid, const QString &person, const QString &status,
               const QString &note, const QString &rawJson, StagingRow *out, QString *error);

    /// 归档到场次；ids 为空表示全部未归档记录。返回成功写入考勤的条数。
    /// 只有「签到成功」或「确认是重复记录」的条目才会标记为已归档；
    /// 被拒绝的条目保持待处理，原因写进暂存记录的 message 与 failures。
    int archive(const QVector<qint64> &ids, qint64 sessionId, const QString &actor,
                const QString &ip, QString *error,
                QVector<ArchiveFailure> *failures = nullptr, int *ignoredCount = nullptr);

    /// 空闲自动归档：距最后一次推送超过阈值就归档到目标场次
    int sweepAuto(QString *error);

    /// 空闲阈值（分钟），设置项 wps.autoArchiveMinutes，默认 30
    int idleMinutes() const;
    /// 「无归档目标」暂存记录的保留分钟数（设置项 wps.stagingTtlMinutes，默认 15）
    int staleTtlMinutes() const;

    /// 目标场次：设置 wps.sessionId 优先，其次按日期匹配，最后取最新场次
    qint64 resolveTargetSession(const QString &isoDate, QString *error) const;

private:
    /// 该场次该学生是否有「不是本条答卷产生」的有效签到；ownerKey 回传最近一次幂等键。
    bool hasForeignCheckin(qint64 sessionId, qint64 studentId, qint64 stagingId,
                           QString *ownerKey, QString *error) const;
    /// 撤销「本条答卷」写给某学生的考勤（只动 wps-stage-<id> 产生的记录）。
    /// 返回给用户看的说明；无需说明时返回空串。
    QString revokeAnswerAttendance(const StagingRow &staging, qint64 studentId);

    Repository &m_repository;
    CheckinService &m_checkin;
};

} // namespace ov
