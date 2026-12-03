// ============================================================
// db/repository.h
// 职责：数据访问层：SQL 与仓储实现（一律参数绑定，禁止拼接用户数据）
// 约定：所有用户输入走 addBindValue；动态表名/列名必须先过白名单再 quoteIdentifier
// ============================================================
#pragma once

// ============================================================
// Repository：所有 SQL 的唯一出口。
// 实现按聚合拆分在同目录的 repository_*.cpp 中：
//   repository_students.cpp   学生
//   repository_sessions.cpp   场次 + 座位
//   repository_attendance.cpp 考勤明细
//   repository_users.cpp      后台用户
//   repository_admin.cpp      设置 / 审计 / 概览
//   repository_browse.cpp     数据库可视化 + 只读 SQL
//   repository_import.cpp     批量导入
//   repository_checkin.cpp    签到事件 / 身份绑定 / 机器凭证 / 教室
// 本头文件只声明接口：按业务分组、方法名即文档。
// ============================================================

#include "domain/models.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPair>
#include <QSqlDatabase>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

namespace ov {

class Database;

class Repository
{
public:
    explicit Repository(Database &database);

    QSqlDatabase connection() const;

    // ======================= 学生 =======================
    bool listStudents(const QString &keyword, QVector<StudentRow> *out, QString *error) const;
    bool studentById(qint64 id, StudentRow *out, QString *error) const;
    bool studentByNo(const QString &studentNo, StudentRow *out, QString *error) const;
    bool createStudent(const StudentRow &row, qint64 *newId, QString *error);
    bool updateStudent(const StudentRow &row, QString *error);
    /// 删除学生：级联删除其考勤与座位记录。
    bool deleteStudent(qint64 id, QString *error);

    // ======================= 场次 =======================
    bool listSessions(int limit, int offset, QVector<SessionRow> *out, int *totalCount,
                      QString *error) const;
    bool sessionById(qint64 id, SessionRow *out, QString *error) const;
    bool sessionByDate(const QString &isoDate, SessionRow *out, QString *error) const;
    bool latestSession(SessionRow *out, bool *found, QString *error) const;
    /// 新建场次（同名日期已存在则失败）。
    /// initialStatus 决定明细的初始状态：present=默认全勤（手动点名），
    /// absent=默认全部未到（按签到/表单回填）。传空则按 present 处理。
    bool createSession(const QString &date, const QString &course, const QString &avgTime,
                       const QString &initialStatus, SessionRow *created, QString *error);
    bool updateSession(const SessionRow &row, QString *error);
    bool deleteSession(qint64 id, QString *error);
    // ---- WPS 表单（多表单管理）----
    bool listWpsForms(QVector<WpsFormRow> *out, QString *error) const;
    bool wpsFormById(qint64 id, WpsFormRow *out, QString *error) const;
    bool wpsFormByToken(const QString &token, WpsFormRow *out, QString *error) const;
    bool createWpsForm(const QString &name, const QString &token, qint64 *newId, QString *error);
    bool updateWpsForm(qint64 id, const QString &name, qint64 targetSessionId, QString *error);
    bool deleteWpsForm(qint64 id, QString *error);
    bool touchWpsForm(qint64 id, const QString &pushAt, const QString &bindAt, QString *error);

    // ---- WPS 暂存池 ----
    bool insertStaging(const StagingRow &row, qint64 *newId, QString *error);
    bool updateStagingFormId(qint64 id, qint64 formId, QString *error);
    int countStagingPending(qint64 formId, QString *error) const;
    bool listStaging(int limit, bool onlyUnarchived, QVector<StagingRow> *out, QString *error) const;
    bool stagingById(qint64 id, StagingRow *out, QString *error) const;
    bool deleteStaging(qint64 id, QString *error);
    /// 该场次该学生「最近一次接受」的签到事件幂等键（判断考勤当前由谁写入）
    QString latestAcceptedCheckinKeyFor(qint64 sessionId, qint64 studentId,
                                        QString *error) const;
    /// 写回暂存记录的提示信息（归档被拒绝时说明原因，成功后清空）
    bool setStagingMessage(qint64 id, const QString &message, QString *error);
    /// 清空未归档记录（formId>0 时只清该表单）
    int clearStagingPending(qint64 formId, QString *error);
    /// 删除「所属表单未定向（Free）」且超过 ttlMinutes 的未归档记录
    int deleteStaleFreeStaging(int ttlMinutes, QString *error);
    /// 按 WPS 答卷 id 找暂存记录（提交后被修改时用来原地更新）
    bool stagingByAid(const QString &aid, StagingRow *out, QString *error) const;
    /// 原地更新一条暂存记录（答卷被修改）
    bool updateStagingAnswer(qint64 id, const QString &person, const QString &studentNo,
                             qint64 studentId, const QString &status, const QString &note,
                             const QString &outcome, const QString &message,
                             const QString &rawJson, const QString &pushedAt, QString *error);
    /// 手工把一条暂存记录指向某个学生（用于「查无此人」的记录）
    bool updateStagingStudent(qint64 id, const QString &studentNo, qint64 studentId,
                              const QString &studentName, QString *error);
    bool latestStagingPush(QDateTime *out, bool *found, QString *error) const;
    /// 把指定记录标记为已归档到某场次；ids 为空表示全部未归档记录。
    bool markStagingArchived(const QVector<qint64> &ids, qint64 sessionId, QString *error);
    /// 只保留最近 keep 条，超出按 pushed_at 删除最早的。
    bool pruneStaging(int keep, QString *error);

    /// 依据 attendance_records 反算 total/present/late/early/absent/leave/rate。
    bool recomputeSession(qint64 id, QString *error);

    // ======================= 考勤 =======================
    bool attendanceForSession(qint64 sessionId, QVector<AttendanceRow> *out, QString *error) const;
    bool attendanceOf(qint64 sessionId, qint64 studentId, AttendanceRow *out, QString *error) const;
    bool setAttendance(qint64 sessionId, qint64 studentId, const QString &status, QString *error);
    bool setAttendanceNote(qint64 sessionId, qint64 studentId, const QString &note, QString *error);
    /// 撤销某场次某学生的考勤明细（答卷改人时用），并重算场次统计。
    bool removeAttendance(qint64 sessionId, qint64 studentId, QString *error);
    bool setAttendanceBatch(qint64 sessionId,
                            const QVector<QPair<qint64, QString>> &updates, QString *error);

    // ======================= 座位 =======================
    bool seatsForSession(qint64 sessionId, QJsonArray *out, QString *error) const;
    /// 整场替换座位（先删后插，事务内完成）。
    bool replaceSeats(qint64 sessionId, const QJsonArray &seats, QString *error);

    // ======================= 用户 =======================
    bool listUsers(QVector<UserRow> *out, QString *error) const;
    bool userById(qint64 id, UserRow *out, QString *error) const;
    bool createUser(const UserRow &row, const QString &password, qint64 *newId, QString *error);
    bool updateUser(const UserRow &row, QString *error);
    bool setUserPassword(qint64 id, const QString &password, QString *error);
    bool deleteUser(qint64 id, QString *error);
    int countRole(const QString &role, QString *error) const;

    // ======================= 设置 =======================
    QString setting(const QString &key, const QString &fallback = QString()) const;
    bool setSetting(const QString &key, const QString &value, QString *error);
    QJsonObject allSettings() const;

    // ======================= 审计 =======================
    bool appendAudit(qint64 userId, const QString &username, const QString &action,
                     const QString &detail, const QString &ip, QString *error);
    bool listAudit(int limit, int offset, QVector<AuditRow> *out, int *totalCount,
                   QString *error) const;

    // ======================= 数据库可视化 =======================
    QStringList tableNames(QString *error) const;
    bool tableExists(const QString &table) const;
    bool tableSchema(const QString &table, QJsonArray *out, QString *error) const;
    bool tableRows(const QString &table, int limit, int offset, QJsonArray *out,
                   qint64 *totalCount, QString *error) const;
    /// 只读 SQL 控制台：仅允许 SELECT / WITH / PRAGMA / EXPLAIN。
    bool runReadOnlyQuery(const QString &sql, int limit, QJsonObject *out, QString *error) const;

    // ======================= 报表投影（service/report_service 使用） =======================
    bool reportCounts(int *totalSessions, int *totalStudents, QString *error) const;
    /// 按日期升序返回全部场次（报表用，不分页）。
    bool reportSessions(QVector<SessionRow> *out, QString *error) const;
    /// 学生出勤汇总：checkins 降序、学号升序。
    bool reportStudents(int totalSessions, QVector<ReportStudentRow> *out, QString *error) const;
    /// 最近一场 + 到场座位 + 请假名单 + 特殊情况（带备注）。
    bool reportLatest(SessionRow *session, bool *found, QVector<SessionSeatRow> *seats,
                      QStringList *leaveNames, QVector<SpecialCaseRow> *specialCases,
                      QString *error) const;
    /// 指定场次的同一份明细（报告页「查看场次」下拉用）。
    bool sessionReportDetail(qint64 sessionId, SessionRow *session, bool *found,
                             QStringList *leaveNames, QVector<SpecialCaseRow> *specialCases,
                             QString *error) const;
    QString teacherDisplayName() const;

    // ======================= 集成出箱 =======================
    bool enqueueOutbox(const QString &topic, const QJsonObject &payload, QString *error);
    bool listOutbox(int limit, QVector<OutboxRow> *out, QString *error) const;

    // ======================= 概览 =======================
    QJsonObject overview() const;

    // ======================= 批量导入 =======================
    /// 按 student_no upsert；返回新增/更新条数。
    bool importStudents(const QJsonArray &rows, int *inserted, int *updated, QString *error);
    /// 按 date upsert 场次，并按统计重排考勤明细以保持自洽。
    bool importSessions(const QJsonArray &rows, int *inserted, int *updated, QString *error);

    // ======================= 教室（地理围栏） =======================
    bool listClassrooms(QVector<ClassroomRow> *out, QString *error) const;
    bool classroomById(qint64 id, ClassroomRow *out, QString *error) const;
    bool createClassroom(const ClassroomRow &row, qint64 *newId, QString *error);
    bool updateClassroom(const ClassroomRow &row, QString *error);
    bool deleteClassroom(qint64 id, QString *error);

    // ======================= 机器凭证（Bot / WPS） =======================
    bool listApiClients(QVector<ApiClientRow> *out, QString *error) const;
    bool apiClientById(qint64 id, ApiClientRow *out, QString *error) const;
    /// keyHash 为 SHA-256 十六进制；未吊销且命中返回 true。
    bool apiClientByKeyHash(const QString &keyHash, ApiClientRow *out, QString *error) const;
    bool createApiClient(const QString &name, const QString &scopes, const QString &boundIp,
                         const QString &keyHash, qint64 *newId, QString *error);
    bool touchApiClient(qint64 id);
    bool revokeApiClient(qint64 id, bool revoked, QString *error);
    bool deleteApiClient(qint64 id, QString *error);

    // ======================= 身份绑定 =======================
    bool listIdentities(const QString &channel, QVector<IdentityRow> *out, QString *error) const;
    bool upsertIdentity(const QString &channel, const QString &externalId, qint64 studentId,
                        qint64 *newId, QString *error);
    bool deleteIdentity(qint64 id, QString *error);
    /// (channel, externalId) → student_id；未绑定返回 0。
    qint64 studentIdForIdentity(const QString &channel, const QString &externalId) const;

    // ======================= 签到事件 =======================
    bool insertCheckinEvent(const CheckinEventRow &row, qint64 *newId, QString *error);
    bool checkinEventByIdempotencyKey(const QString &key, CheckinEventRow *out,
                                      QString *error) const;
    bool listCheckinEvents(qint64 sessionId, const QString &channel, const QString &result,
                           int limit, int offset, QVector<CheckinEventRow> *out,
                           int *totalCount, QString *error) const;
    /// 该生最近一条事件（用于"速度异常"判定）。
    bool latestEventForStudent(qint64 studentId, CheckinEventRow *out, bool *found,
                               QString *error) const;

private:
    /// 把一场的考勤明细按给定统计重排（present → leave → absent → late → early）。
    bool redistributeAttendance(qint64 sessionId, const SessionRow &stats, QString *error);
    bool applySessionStats(qint64 sessionId, const SessionRow &stats, QString *error);

    Database &m_database;
};

} // namespace ov
