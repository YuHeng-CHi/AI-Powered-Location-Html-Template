// ============================================================
// service/report_service.cpp
// 职责：业务用例层：编排仓储与外部集成，承接 api 层调用
// 约定：入参做校验，失败返回领域结果/错误信息，不抛异常跨越层
// ============================================================
#include "report_service.h"

#include "auth/password.h"
#include "core/version.h"
#include "db/database.h"
#include "db/repository.h"
#include "domain/attendance_rules.h"

#include <QDate>
#include <QJsonArray>

namespace ov {

namespace {

QString displayDate(const QString &isoDate)
{
    const QDate date = QDate::fromString(isoDate, Qt::ISODate);
    if (!date.isValid())
        return isoDate;
    return QStringLiteral("%1/%2").arg(date.month()).arg(date.day());
}

QJsonArray seatArray(const QVector<SessionSeatRow> &seats)
{
    QJsonArray array;
    for (const SessionSeatRow &seat : seats) {
        QJsonObject item;
        item.insert(QStringLiteral("name"), seat.name);
        item.insert(QStringLiteral("col"), seat.col);
        item.insert(QStringLiteral("row"), seat.row);
        item.insert(QStringLiteral("note"),
                    seat.note.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(seat.note));
        array.append(item);
    }
    return array;
}

} // namespace

ReportService::ReportService(Database &database, Repository &repository)
    : m_database(database)
    , m_repository(repository)
{
}

QJsonObject ReportService::sessionJson(const SessionRow &row)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(row.id));
    object.insert(QStringLiteral("date"), displayDate(row.date));
    object.insert(QStringLiteral("dateIso"), row.date);
    object.insert(QStringLiteral("course"), row.course);
    object.insert(QStringLiteral("total"), row.total);
    object.insert(QStringLiteral("present"), row.present);
    object.insert(QStringLiteral("late"), row.late);
    object.insert(QStringLiteral("early"), row.early);
    object.insert(QStringLiteral("absent"), row.absent);
    object.insert(QStringLiteral("leave"), row.leave);
    object.insert(QStringLiteral("special"), row.special);
    object.insert(QStringLiteral("rate"), rules::roundOne(row.rate));
    object.insert(QStringLiteral("avgTime"), row.avgTime);
    object.insert(QStringLiteral("weekday"), row.weekday);
    object.insert(QStringLiteral("realtime"), row.realtime);
    return object;
}

QJsonObject ReportService::studentJson(const ReportStudentRow &row)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(row.id));
    object.insert(QStringLiteral("studentNo"), row.studentNo);
    object.insert(QStringLiteral("name"), row.name);
    object.insert(QStringLiteral("checkins"), row.checkins);
    object.insert(QStringLiteral("late"), row.late);
    object.insert(QStringLiteral("rate"), rules::roundOne(row.rate));
    object.insert(QStringLiteral("streak"), row.streak);
    object.insert(QStringLiteral("status"), row.status);
    object.insert(QStringLiteral("onLeave"), row.onLeave);
    return object;
}

bool ReportService::build(QJsonObject *out, QString *error) const
{
    int totalSessions = 0;
    int totalStudents = 0;
    if (!m_repository.reportCounts(&totalSessions, &totalStudents, error))
        return false;

    QVector<SessionRow> sessions;
    if (!m_repository.reportSessions(&sessions, error))
        return false;

    QVector<ReportStudentRow> students;
    if (!m_repository.reportStudents(totalSessions, &students, error))
        return false;

    SessionRow latestSession;
    bool hasLatest = false;
    QVector<SessionSeatRow> seats;
    QStringList leaveNames;
    QVector<SpecialCaseRow> specialCases;
    if (!m_repository.reportLatest(&latestSession, &hasLatest, &seats, &leaveNames,
                                   &specialCases, error))
        return false;

    QJsonObject meta;
    meta.insert(QStringLiteral("className"),
                m_repository.setting(QStringLiteral("class.name"), QStringLiteral("班级")));
    meta.insert(QStringLiteral("term"), m_repository.setting(QStringLiteral("class.term"), QString()));
    meta.insert(QStringLiteral("teacher"), m_repository.teacherDisplayName());
    const QString firstDate = sessions.isEmpty() ? QStringLiteral("—") : sessions.first().date;
    const QString lastDate = sessions.isEmpty() ? QStringLiteral("—") : sessions.last().date;
    meta.insert(QStringLiteral("period"), QStringLiteral("%1 ~ %2").arg(firstDate, lastDate));
    meta.insert(QStringLiteral("totalSessions"), totalSessions);
    meta.insert(QStringLiteral("totalStudents"), totalStudents);
    meta.insert(QStringLiteral("generatedAt"), auth::currentIsoString());
    meta.insert(QStringLiteral("version"), QString::fromLatin1(kAppVersion));

    QJsonArray sessionArray;
    for (const SessionRow &row : sessions)
        sessionArray.append(sessionJson(row));

    QJsonArray studentArray;
    for (const ReportStudentRow &row : students)
        studentArray.append(studentJson(row));

    // 没有场次时必须给 null：空对象 {} 在前端是 truthy，
    // 会让"最近一场"卡去读 latest.session.date 而崩掉整页。
    QJsonObject latest;
    if (hasLatest) {
        latest.insert(QStringLiteral("session"), sessionJson(latestSession));
        latest.insert(QStringLiteral("seats"), seatArray(seats));
        QJsonArray leaveArray;
        for (const QString &name : leaveNames)
            leaveArray.append(name);
        latest.insert(QStringLiteral("leaveNames"), leaveArray);

        // 特殊情况：名字（兼容旧前端）+ 带备注的明细（页面显示「谁、为什么」）
        QJsonArray specialNameArray;
        QJsonArray specialArray;
        for (const SpecialCaseRow &item : specialCases) {
            specialNameArray.append(item.name);
            QJsonObject entry;
            entry.insert(QStringLiteral("name"), item.name);
            entry.insert(QStringLiteral("note"), item.note);
            specialArray.append(entry);
        }
        latest.insert(QStringLiteral("specialNames"), specialNameArray);
        latest.insert(QStringLiteral("specials"), specialArray);
        latest.insert(QStringLiteral("rows"), 6);
        QJsonArray cols;
        for (const char *label : {"左侧", "中左", "中右", "右侧"})
            cols.append(QString::fromUtf8(label));
        latest.insert(QStringLiteral("cols"), cols);
        latest.insert(QStringLiteral("timeLabel"),
                      m_repository.setting(QStringLiteral("class.timeLabel"),
                                           QStringLiteral("早八 · 08:00 接龙")));
    }

    out->insert(QStringLiteral("meta"), meta);
    out->insert(QStringLiteral("sessions"), sessionArray);
    out->insert(QStringLiteral("students"), studentArray);
    out->insert(QStringLiteral("latest"),
                hasLatest ? QJsonValue(latest) : QJsonValue(QJsonValue::Null));
    return true;
}

bool ReportService::sessionDetail(qint64 sessionId, bool *found, QJsonObject *out,
                                   QString *error) const
{
    SessionRow session;
    bool hasSession = false;
    QStringList leaveNames;
    QVector<SpecialCaseRow> specialCases;
    if (!m_repository.sessionReportDetail(sessionId, &session, &hasSession, &leaveNames,
                                          &specialCases, error)) {
        return false;
    }
    if (found)
        *found = hasSession;
    if (!hasSession)
        return true;

    QJsonArray leaveArray;
    for (const QString &name : leaveNames)
        leaveArray.append(name);

    QJsonArray specialArray;
    for (const SpecialCaseRow &item : specialCases) {
        QJsonObject entry;
        entry.insert(QStringLiteral("name"), item.name);
        entry.insert(QStringLiteral("note"), item.note);
        specialArray.append(entry);
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("session"), sessionJson(session));
    payload.insert(QStringLiteral("leaveNames"), leaveArray);
    payload.insert(QStringLiteral("specials"), specialArray);
    payload.insert(QStringLiteral("timeLabel"), QStringLiteral("历史场次"));
    if (out)
        *out = payload;
    return true;
}

bool ReportService::sessions(int limit, QJsonArray *out, int *total, QString *error) const
{
    int totalSessions = 0;
    int totalStudents = 0;
    if (!m_repository.reportCounts(&totalSessions, &totalStudents, error))
        return false;
    if (total)
        *total = totalSessions;

    QVector<SessionRow> rows;
    // limit<=0 表示"全部"；Repository 的 LIMIT 不接受 0，用一个大上限代替
    const int pageSize = limit > 0 ? limit : 100000;
    if (!m_repository.listSessions(pageSize, 0, &rows, nullptr, error))
        return false;

    // listSessions 按日期倒序分页；报表口径需要升序，这里翻转回来。
    QJsonArray array;
    for (int i = rows.size() - 1; i >= 0; --i)
        array.append(sessionJson(rows.at(i)));
    if (out)
        *out = array;
    return true;
}

bool ReportService::students(int limit, QJsonArray *out, int *total, QString *error) const
{
    int totalSessions = 0;
    int totalStudents = 0;
    if (!m_repository.reportCounts(&totalSessions, &totalStudents, error))
        return false;
    if (total)
        *total = totalStudents;

    QVector<ReportStudentRow> rows;
    if (!m_repository.reportStudents(totalSessions, &rows, error))
        return false;

    QJsonArray array;
    const int count = limit > 0 ? qMin(limit, static_cast<int>(rows.size()))
                                : static_cast<int>(rows.size());
    for (int i = 0; i < count; ++i)
        array.append(studentJson(rows.at(i)));
    if (out)
        *out = array;
    return true;
}

} // namespace ov
