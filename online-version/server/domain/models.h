// ============================================================
// domain/models.h
// 职责：领域模型与考勤规则（纯逻辑，不依赖 DB / HTTP）
// 约定：保持无副作用、可单元测试
// ============================================================
#pragma once

// ============================================================
// 领域模型：跨层传递的纯数据结构。
// 约定：只放字段，不放行为；所有层（api/service/db/ui）都用这里的定义，
// 不允许在各自文件里再定义一份"类似的"结构体。
// ============================================================

#include <QString>

namespace ov {

/// 学生（students 表）。
struct StudentRow
{
    qint64 id = 0;
    QString studentNo;
    QString name;
};

/// 一张已绑定的 WPS 表单（一张表单一个令牌，推送按令牌归属）。
struct WpsFormRow {
    qint64 id = 0;
    QString name;
    QString formId;
    QString token;
    qint64 targetSessionId = 0;  ///< 0 = Free（未定向）
    QString lastPushAt;
    QString lastBindAt;
    QString createdAt;
    int pendingCount = 0;        ///< 待归档条数（查询时填充）
};

/// WPS 暂存池里的一条打卡记录（尚未归档到场次）。
struct StagingRow
{
    qint64 id = 0;
    QString person;      ///< 表单里原样的「打卡人信息」
    QString studentNo;   ///< 解析出的学号（解析失败为空）
    qint64 studentId = 0;
    QString studentName;
    QString status;      ///< present / late / leave
    QString note;
    QString outcome;     ///< staged / archived / unresolved
    QString message;
    QString rawJson;
    QString pushedAt;
    qint64 sessionId = 0;
    QString archivedAt;
    qint64 formId = 0;  ///< 归属的 wps_forms.id
    QString aid;       ///< WPS 答卷 id，用于识别「同一条被修改」
    int editCount = 0; ///< 被修改的次数
};
/// 场次（checkin_sessions 表）。统计字段由 attendance_records 反算，保证与明细一致。
struct SessionRow
{
    qint64 id = 0;
    QString date;      ///< ISO yyyy-MM-dd
    QString course;
    int total = 0;
    int present = 0;
    int late = 0;
    int early = 0;
    int absent = 0;
    int leave = 0;
    int special = 0;  ///< 特殊情况（备注）
    double rate = 0.0;
    QString avgTime;
    int weekday = 0;   ///< 0=周一 … 6=周日
    bool realtime = false;
    QString windowStart;   ///< 签到窗开始（HH:mm），空表示不限
    QString windowEnd;     ///< 签到窗结束（HH:mm）
    qint64 classroomId = 0; ///< 关联的教室（0 = 未指定，不接受地理签到）
};

/// 考勤明细（attendance_records + students）。
struct AttendanceRow
{
    QString note;   ///< 备注（区分特殊情况等）
    qint64 studentId = 0;
    QString studentNo;
    QString name;
    QString status;   ///< present / late / early / absent / leave
};

/// 特殊情况明细（报告页要显示「谁、为什么」）：
/// 状态为 special 的学生 + 考勤备注（老师/WPS 填的那句话）。
struct SpecialCaseRow
{
    QString name;
    QString note;
};

/// 后台用户（users 表，不含密码字段）。
struct UserRow
{
    qint64 id = 0;
    QString username;
    QString displayName;
    QString role;      ///< admin / student（v2.2 起不再有 teacher）
    qint64 studentId = 0; ///< 绑定的学生（0 = 未绑定；学生账号注册时指定）
    QString createdAt;
    QString lastLoginAt;
};

/// 操作审计（audit_log 表）。
struct AuditRow
{
    qint64 id = 0;
    QString username;
    QString action;
    QString detail;
    QString ip;
    QString createdAt;
};

/// 教室与地理围栏（classrooms 表）。
struct ClassroomRow
{
    qint64 id = 0;
    QString name;
    double latitude = 0.0;
    double longitude = 0.0;
    int radiusM = 120;
    int accuracyLimitM = 50;
    QString note;
};

/// 机器凭证（api_clients 表，key_hash 不出库）。
struct ApiClientRow
{
    qint64 id = 0;
    QString name;
    QString scopes;    ///< 逗号分隔，例如 "checkin:write,report:read"
    QString boundIp;   ///< 可空；逗号分隔的 IP 白名单
    bool revoked = false;
    QString createdAt;
    QString lastUsedAt;
};

/// 外部身份绑定（identities 表）：微信 openid / 学号 / 设备号 → 学生。
struct IdentityRow
{
    qint64 id = 0;
    QString channel;     ///< wechat / wps / geo / student_no
    QString externalId;
    qint64 studentId = 0;
    QString createdAt;
};

/// 签到事件（checkin_events 表）：渠道无关的签到流水。
struct CheckinEventRow
{
    qint64 id = 0;
    QString channel;
    qint64 sessionId = 0;
    qint64 studentId = 0;
    QString status;
    QString occurredAt;
    QString receivedAt;
    double confidence = 1.0;
    QString idempotencyKey;
    QString result;      ///< accepted / rejected / duplicate
    QString reason;
    QString evidenceJson;
};

/// 座位（session_seats + students）。
struct SessionSeatRow
{
    QString name;
    int col = 0;
    int row = 1;
    QString note;
};

/// 报表投影：学生出席汇总（由 SQL 聚合得出，不是原始表明细）。
struct ReportStudentRow
{
    qint64 id = 0;
    QString studentNo;
    QString name;
    int checkins = 0;
    int late = 0;
    double rate = 0.0;
    int streak = 0;
    QString status;      ///< ok / warn / bad
    bool onLeave = false;
};

/// 集成出箱（integration_outbox 表）。
struct OutboxRow
{
    qint64 id = 0;
    QString topic;
    QString payload;
    QString status;
    int attempts = 0;
    QString lastError;
    QString createdAt;
};

} // namespace ov
