#pragma once

// ============================================================
// service/admin_service.h · 管理操作用例（控制台侧）
// 职责：学生/场次/用户 的增删改校验 + 审计留痕后写入仓储。
//       Qt 页面不再直接调 Repository 的写方法，统一走这里，
//       与网页后台（api → service → db）保持在同一条数据路径上。
// 约定：失败返回 false 并写 error（中文，可直接展示给用户）。
// ============================================================

#include "db/repository.h"

#include <QString>

#include <memory>

namespace ov {

class AdminService
{
public:
    explicit AdminService(Repository &repository);

    // ---- 学生 ----
    bool createStudent(const StudentRow &row, qint64 *newId, QString *error);
    bool updateStudent(const StudentRow &row, QString *error);
    bool deleteStudent(qint64 id, QString *error);

    // ---- 场次 ----
    bool createSession(const QString &date, const QString &course, const QString &avgTime,
                       const QString &initialStatus, SessionRow *created, QString *error);
    bool updateSession(const SessionRow &row, QString *error);
    bool deleteSession(qint64 id, QString *error);

    // ---- 后台用户 ----
    bool createUser(const UserRow &row, const QString &password, qint64 *newId, QString *error);
    bool updateUser(const UserRow &row, QString *error);
    bool setUserPassword(qint64 id, const QString &password, QString *error);
    bool deleteUser(qint64 id, QString *error);

private:
    bool validateStudent(const StudentRow &row, QString *error) const;
    bool validateUser(const UserRow &row, const QString &password, QString *error) const;
    void audit(const QString &action, const QString &detail);

    Repository &m_repository;
};

} // namespace ov
