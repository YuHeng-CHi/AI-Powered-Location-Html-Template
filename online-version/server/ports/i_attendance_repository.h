// ============================================================
// ports/i_attendance_repository.h
// 职责：抽象接口（端口）：供上层依赖、便于替换实现
// ============================================================
#pragma once

// ============================================================
// ports/i_attendance_repository.h · 数据访问抽象
// ------------------------------------------------------------
// Repository 目前是具体 SQLite 实现。这里抽出业务真正依赖的
// 最小方法集，方便以后替换存储（如换成 Postgres 或云端 API）。
//
// 注意：不是所有 Repository 方法都需要抽象——只抽跨存储语义一致的。
// ============================================================

#include <QString>
#include <QVector>

#include "domain/models.h"

namespace ov::ports {

class IAttendanceRepository
{
public:
    virtual ~IAttendanceRepository() = default;

    virtual bool listSessions(int limit, QVector<SessionRow> *out, QString *error) const = 0;
    virtual bool sessionById(qint64 id, SessionRow *out, QString *error) const = 0;
    virtual bool attendanceForSession(qint64 sessionId, QVector<AttendanceRow> *out,
                                      QString *error) const = 0;
    virtual bool setAttendance(qint64 sessionId, qint64 studentId, const QString &status,
                               QString *error) = 0;
    virtual bool setAttendanceNote(qint64 sessionId, qint64 studentId, const QString &note,
                                   QString *error) = 0;
    virtual bool recomputeSession(qint64 sessionId, QString *error) = 0;
};

} // namespace ov::ports
