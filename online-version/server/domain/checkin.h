// ============================================================
// domain/checkin.h
// 职责：领域模型与考勤规则（纯逻辑，不依赖 DB / HTTP）
// 约定：保持无副作用、可单元测试
// ============================================================
#pragma once

// ============================================================
// 签到契约：渠道无关的请求 / 结果 / 拒绝原因。
// 任何新渠道（微信、WPS、地理围栏、硬件闸机）都只需把自己的原始消息
// 归一化成这里的 Request，然后交给 CheckinService::submit()。
// 不要为某个渠道单独设计写库路径。
// ============================================================

#include "domain/models.h"

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace ov::checkin {

/// 签到来源渠道。
enum class Channel { Manual, Wechat, Wps, Geo };

QString channelName(Channel channel);
Channel channelFromName(const QString &name);
QStringList channelNames();

/// 处理结果：接受 / 拒绝 / 重复。
enum class Outcome { Accepted, Rejected, Duplicate };
QString outcomeName(Outcome outcome);

/// 渠道无关的签到请求。
struct Request
{
    Channel channel = Channel::Manual;

    // 定位场次：优先 sessionId，其次 (sessionDate, sessionCourse)
    qint64 sessionId = 0;
    QString sessionDate;
    QString sessionCourse;

    // 定位学生：优先 studentId，其次 studentNo，最后用 (channel, channelUserId) 查 identities
    qint64 studentId = 0;
    QString studentNo;
    QString channelUserId;

    QString status = QStringLiteral("present");
    /// 备注（WPS「特殊情况/请假」后面填的那句话）。非空时随考勤一起落库，
    /// 以前只写进事件证据，导致考勤明细的备注列一直是空的。
    QString note;
    QDateTime occurredAt;          ///< 空表示"现在"
    double confidence = 1.0;
    QString idempotencyKey;
    QJsonObject evidence;          ///< 渠道原始证据（坐标、消息 id、文档行号…）
    bool force = false;            ///< 仅管理员：跳过时间窗/围栏/降级保护
};

/// 处理结果。即使被拒绝也会带回落库的事件（便于审计与申诉）。
struct Result
{
    Outcome outcome = Outcome::Rejected;
    QString reason;                ///< 拒绝码，见 reason 命名空间
    QString message;               ///< 面向人的中文说明

    CheckinEventRow event;
    SessionRow session;
    AttendanceRow attendance;

    bool ok() const { return outcome != Outcome::Rejected; }
};

/// 拒绝原因码（与 docs/API-DESIGN.md 保持一致）。
namespace reason {
inline constexpr const char *kUnknownStudent = "unknown_student";
inline constexpr const char *kUnknownSession = "unknown_session";
inline constexpr const char *kInvalidStatus = "invalid_status";
inline constexpr const char *kOutOfWindow = "out_of_window";
inline constexpr const char *kOutOfFence = "out_of_fence";
inline constexpr const char *kLowAccuracy = "low_accuracy";
inline constexpr const char *kImpossibleTravel = "impossible_travel";
inline constexpr const char *kUntrustedSource = "untrusted_source";
inline constexpr const char *kDowngradeDenied = "downgrade_denied";
inline constexpr const char *kNotConfigured = "not_configured";
} // namespace reason

} // namespace ov::checkin
