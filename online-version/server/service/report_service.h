// ============================================================
// service/report_service.h
// 职责：业务用例层：编排仓储与外部集成，承接 api 层调用
// 约定：入参做校验，失败返回领域结果/错误信息，不抛异常跨越层
// ============================================================
#pragma once

// ============================================================
// 报表服务：把 db 的投影结果拼装成 /api/report 的响应形状。
// 这里只做"组装与文案"，不做 SQL（SQL 在 db/repository_report.cpp）。
// 前台页面、CSV 导出、桌面控制台都复用同一份报表。
// ============================================================

#include "domain/models.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace ov {

class Database;
class Repository;

class ReportService
{
public:
    ReportService(Database &database, Repository &repository);

    /// 完整报表（sessions + students + latest + meta）。
    bool build(QJsonObject *out, QString *error) const;

    /// 场次列表（可分页）；total 返回总场次数。
    bool sessions(int limit, QJsonArray *out, int *total, QString *error) const;
    /// 指定场次的同一份明细（请假名单 + 特殊情况含备注），报告页「查看场次」用。
    bool sessionDetail(qint64 sessionId, bool *found, QJsonObject *out, QString *error) const;
    /// 学生列表（可分页）；total 返回总人数。
    bool students(int limit, QJsonArray *out, int *total, QString *error) const;

private:
    /// 报表里场次的序列化形状（date 为 "11/27" 展示格式）。
    static QJsonObject sessionJson(const SessionRow &row);
    static QJsonObject studentJson(const ReportStudentRow &row);

    Database &m_database;
    Repository &m_repository;
};

} // namespace ov
