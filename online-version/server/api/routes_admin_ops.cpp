// ============================================================
// api/routes_admin_ops.cpp
// 职责：接口分组：admin_ops 相关端点（响应走协议 v2 包络）
// 接口：
//   GET /api/admin/overview
//   GET /api/admin/logs
//   GET /api/admin/audit
//   GET /api/admin/db/tables
//   GET /api/admin/db/tables/:name
//   POST /api/admin/db/query
//   GET /api/admin/settings
//   PUT /api/admin/settings
//   POST /api/admin/import/students
//   POST /api/admin/import/sessions
//   GET /api/admin/export/attendance.csv
//   GET /api/admin/export/users.csv
//   GET /api/admin/export/audit.csv
//   POST /api/admin/backup
//   …等 16 个端点
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#include "routes.h"

#include "api_common.h"
#include "api_context.h"
#include "auth/session.h"
#include "core/logging.h"
#include "core/runtime.h"
#include "csv.h"
#include "db/database.h"
#include "db/repository.h"
#include "http/router.h"
#include "serialize.h"
#include "service/integration_service.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace ov {

// ============================================================
// 后台运维接口：日志 / 审计 / 数据库浏览 / 设置 / 导入导出 / 备份 / 出箱。
// ============================================================

void registerAdminOpsRoutes(Router &router, ApiContext &context)
{
    // ---------------- 概览（后台首页） ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/overview"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const ServerRuntime &runtime = ServerRuntime::instance();
        QJsonObject service;
        service.insert(QStringLiteral("listening"), runtime.listening());
        service.insert(QStringLiteral("host"), runtime.listenHost());
        service.insert(QStringLiteral("port"), runtime.listenPort());
        service.insert(QStringLiteral("uptimeSeconds"),
                       QJsonValue(static_cast<double>(runtime.uptimeSeconds())));
        service.insert(QStringLiteral("requests"),
                       QJsonValue(static_cast<double>(runtime.requestCount())));
        service.insert(QStringLiteral("errors"),
                       QJsonValue(static_cast<double>(runtime.errorCount())));
        service.insert(QStringLiteral("version"), runtime.version());
        service.insert(QStringLiteral("webRoot"), runtime.webRoot());
        service.insert(QStringLiteral("dbPath"), runtime.dbPath());
        service.insert(QStringLiteral("logDir"), runtime.logDir());
        service.insert(QStringLiteral("startedAt"),
                       runtime.processStartedAt().toString(Qt::ISODate));

        QJsonObject payload;
        payload.insert(QStringLiteral("overview"), context.repository->overview());
        payload.insert(QStringLiteral("service"), service);
        payload.insert(QStringLiteral("settings"), context.repository->allSettings());
        payload.insert(QStringLiteral("me"), api::toJson(*caller.user));
        return ov::ok(payload);
    });

    // ---------------- 运行日志 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/logs"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const int limit = parseLimitParam(request, 200, 1000);
        if (limit < 0)
            return badRequest(QStringLiteral("limit 参数无效"));

        bool hasAfter = false;
        const qint64 after = request.queryValue(QStringLiteral("after")).toLongLong(&hasAfter);
        const LogLevel threshold =
            logLevelFromName(request.queryValue(QStringLiteral("level"), QStringLiteral("debug")));

        LogHub &hub = LogHub::instance();
        const QList<LogEntry> entries = hasAfter ? hub.since(after, limit) : hub.recent(limit);

        QJsonArray array;
        for (const LogEntry &entry : entries) {
            if (!LogHub::levelAtLeast(entry.level, threshold))
                continue;
            QJsonObject item;
            item.insert(QStringLiteral("sequence"), QJsonValue(entry.sequence));
            item.insert(QStringLiteral("time"), entry.timeText());
            item.insert(QStringLiteral("level"), entry.levelText());
            item.insert(QStringLiteral("category"), entry.category);
            item.insert(QStringLiteral("message"), entry.message);
            array.append(item);
        }

        QJsonObject payload;
        payload.insert(QStringLiteral("entries"), array);
        payload.insert(QStringLiteral("lastSequence"), QJsonValue(hub.lastSequence()));
        payload.insert(QStringLiteral("logFile"), hub.currentFilePath());
        payload.insert(QStringLiteral("logDir"), hub.logDirectory());
        payload.insert(QStringLiteral("capacity"), hub.capacity());
        return ov::ok(payload);
    });

    // ---------------- 操作审计 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/audit"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const int limit = parseLimitParam(request, 100, 500);
        if (limit < 0)
            return badRequest(QStringLiteral("limit 参数无效"));
        const int offset = parseOffsetParam(request);

        QVector<AuditRow> rows;
        int total = 0;
        QString dbError;
        if (!context.repository->listAudit(limit, offset, &rows, &total, &dbError))
            return internalError(dbError);

        QJsonArray array;
        for (const AuditRow &row : rows)
            array.append(api::toJson(row));

        QJsonObject payload;
        payload.insert(QStringLiteral("entries"), array);
        payload.insert(QStringLiteral("total"), total);
        return ov::ok(payload);
    });

    // ---------------- 数据库可视化 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/db/tables"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        QString dbError;
        const QStringList names = context.repository->tableNames(&dbError);
        if (!dbError.isEmpty() && names.isEmpty())
            return internalError(dbError);

        QJsonArray tables;
        for (const QString &name : names) {
            QJsonObject table;
            table.insert(QStringLiteral("name"), name);
            QJsonArray columns;
            qint64 rows = 0;
            context.repository->tableSchema(name, &columns, nullptr);
            context.repository->tableRows(name, 1, 0, nullptr, &rows, nullptr);
            table.insert(QStringLiteral("columns"), columns);
            table.insert(QStringLiteral("rows"), QJsonValue(static_cast<double>(rows)));
            tables.append(table);
        }

        QJsonObject payload;
        payload.insert(QStringLiteral("tables"), tables);
        payload.insert(QStringLiteral("dbPath"), ServerRuntime::instance().dbPath());
        return ov::ok(payload);
    });

    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/db/tables/:name"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const QString table = request.pathParam(QStringLiteral("name"));
        if (!context.repository->tableExists(table))
            return notFoundResponse(QStringLiteral("数据表不存在：") + table);

        const int limit = parseLimitParam(request, 100, 1000);
        if (limit < 0)
            return badRequest(QStringLiteral("limit 参数无效"));
        const int offset = parseOffsetParam(request);

        QString dbError;
        QJsonArray columns;
        if (!context.repository->tableSchema(table, &columns, &dbError))
            return internalError(dbError);

        QJsonArray rows;
        qint64 total = 0;
        if (!context.repository->tableRows(table, limit, offset, &rows, &total, &dbError))
            return internalError(dbError);

        QJsonObject payload;
        payload.insert(QStringLiteral("name"), table);
        payload.insert(QStringLiteral("columns"), columns);
        payload.insert(QStringLiteral("rows"), rows);
        payload.insert(QStringLiteral("total"), QJsonValue(static_cast<double>(total)));
        payload.insert(QStringLiteral("limit"), limit);
        payload.insert(QStringLiteral("offset"), offset);
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/db/query"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const QString sql = body.value(QStringLiteral("sql")).toString();
        const int limit = qBound(1, body.value(QStringLiteral("limit")).toInt(200), 2000);

        QString dbError;
        QJsonObject result;
        if (!context.repository->runReadOnlyQuery(sql, limit, &result, &dbError))
            return badRequest(dbError);

        recordAudit(context, request, caller, QStringLiteral("db.query"),
                    QStringLiteral("执行查询：%1").arg(sql.left(200)));

        QJsonObject payload;
        payload.insert(QStringLiteral("result"), result);
        return ov::ok(payload);
    });

    // ---------------- 系统设置 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/settings"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject payload;
        payload.insert(QStringLiteral("settings"), context.repository->allSettings());
        return ov::ok(payload);
    });

    router.add(QStringLiteral("PUT"), QStringLiteral("/api/admin/settings"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        QString dbError;
        int updated = 0;
        for (auto it = body.constBegin(); it != body.constEnd(); ++it) {
            if (!it.value().isString())
                continue;
            if (!context.repository->setSetting(it.key(), it.value().toString(), &dbError))
                return badRequest(dbError);
            ++updated;
        }

        recordAudit(context, request, caller, QStringLiteral("settings.update"),
                    QStringLiteral("更新系统设置 %1 项").arg(updated));

        QJsonObject payload;
        payload.insert(QStringLiteral("settings"), context.repository->allSettings());
        payload.insert(QStringLiteral("updated"), updated);
        return ov::ok(payload);
    });

    // ---------------- 批量导入 ----------------
    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/import/students"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const QVector<QStringList> fields = {
            headerAliases({"studentNo", "学号"}),
            headerAliases({"name", "姓名"}),
        };
        QJsonArray rows;
        if (!extractRows(body, fields, &rows, &error))
            return error;

        int inserted = 0;
        int updated = 0;
        QString dbError;
        if (!context.repository->importStudents(rows, &inserted, &updated, &dbError))
            return badRequest(dbError);

        recordAudit(context, request, caller, QStringLiteral("import.students"),
                    QStringLiteral("导入学生：新增 %1，更新 %2").arg(inserted).arg(updated));

        QJsonObject payload;
        payload.insert(QStringLiteral("inserted"), inserted);
        payload.insert(QStringLiteral("updated"), updated);
        payload.insert(QStringLiteral("total"), rows.size());
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/import/sessions"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const QVector<QStringList> fields = {
            headerAliases({"date", "日期"}),
            headerAliases({"course", "课程"}),
            headerAliases({"total", "应到"}),
            headerAliases({"present", "实到"}),
            headerAliases({"late", "迟到"}),
            headerAliases({"early", "早退"}),
            headerAliases({"absent", "缺勤"}),
            headerAliases({"leave", "请假"}),
            headerAliases({"avgTime", "平均时间", "签到时间"}),
        };
        QJsonArray rows;
        if (!extractRows(body, fields, &rows, &error))
            return error;

        int inserted = 0;
        int updated = 0;
        QString dbError;
        if (!context.repository->importSessions(rows, &inserted, &updated, &dbError))
            return badRequest(dbError);

        recordAudit(context, request, caller, QStringLiteral("import.sessions"),
                    QStringLiteral("导入场次：新增 %1，更新 %2").arg(inserted).arg(updated));

        QJsonObject payload;
        payload.insert(QStringLiteral("inserted"), inserted);
        payload.insert(QStringLiteral("updated"), updated);
        payload.insert(QStringLiteral("total"), rows.size());
        return ov::ok(payload);
    });

    // ---------------- 后台导出 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/export/attendance.csv"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        bool ok = false;
        const qint64 sessionId = request.queryValue(QStringLiteral("sessionId")).toLongLong(&ok);
        if (!ok || sessionId <= 0)
            return badRequest(QStringLiteral("缺少 sessionId 参数"));

        SessionRow session;
        QString dbError;
        if (!context.repository->sessionById(sessionId, &session, &dbError))
            return notFoundResponse(QStringLiteral("场次不存在"));

        QVector<AttendanceRow> rows;
        if (!context.repository->attendanceForSession(sessionId, &rows, &dbError))
            return internalError(dbError);

        QVector<QStringList> csvRows;
        csvRows.reserve(rows.size());
        for (const AttendanceRow &row : rows) {
            csvRows.append({row.studentNo, row.name, row.status,
                            QString::number(row.status == QLatin1String("present") ? 1 : 0)});
        }

        const QByteArray csv = buildCsv(
            {QStringLiteral("学号"), QStringLiteral("姓名"), QStringLiteral("状态"),
             QStringLiteral("是否到场")},
            csvRows);
        return attachmentResponse(csv, QStringLiteral("text/csv; charset=utf-8"),
                                  QStringLiteral("考勤明细_%1.csv").arg(session.date),
                                  QStringLiteral("attendance.csv"));
    });

    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/export/users.csv"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        QVector<UserRow> rows;
        QString dbError;
        if (!context.repository->listUsers(&rows, &dbError))
            return internalError(dbError);

        QVector<QStringList> csvRows;
        csvRows.reserve(rows.size());
        for (const UserRow &row : rows) {
            csvRows.append({row.username, row.displayName, row.role, row.createdAt,
                            row.lastLoginAt});
        }

        const QByteArray csv = buildCsv(
            {QStringLiteral("用户名"), QStringLiteral("显示名"), QStringLiteral("角色"),
             QStringLiteral("创建时间"), QStringLiteral("最后登录")},
            csvRows);
        return attachmentResponse(csv, QStringLiteral("text/csv; charset=utf-8"),
                                  QStringLiteral("后台用户.csv"), QStringLiteral("users.csv"));
    });

    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/export/audit.csv"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        QVector<AuditRow> rows;
        int total = 0;
        QString dbError;
        if (!context.repository->listAudit(1000, 0, &rows, &total, &dbError))
            return internalError(dbError);

        QVector<QStringList> csvRows;
        csvRows.reserve(rows.size());
        for (const AuditRow &row : rows)
            csvRows.append({row.createdAt, row.username, row.action, row.detail, row.ip});

        const QByteArray csv = buildCsv(
            {QStringLiteral("时间"), QStringLiteral("操作人"), QStringLiteral("动作"),
             QStringLiteral("详情"), QStringLiteral("来源 IP")},
            csvRows);
        return attachmentResponse(csv, QStringLiteral("text/csv; charset=utf-8"),
                                  QStringLiteral("操作审计.csv"), QStringLiteral("audit.csv"));
    });

    // ---------------- 备份与维护 ----------------
    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/backup"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const QDir dataDir = QFileInfo(ServerRuntime::instance().dbPath()).absoluteDir();
        QDir backupDir(dataDir.filePath(QStringLiteral("backups")));
        if (!backupDir.exists() && !QDir().mkpath(backupDir.absolutePath()))
            return internalError(QStringLiteral("无法创建备份目录"));

        const QString fileName =
            QStringLiteral("attendance-%1.db")
                .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
        const QString target = backupDir.filePath(fileName);

        QString dbError;
        if (!context.database->backupTo(target, &dbError))
            return internalError(dbError);

        const QFileInfo info(target);
        recordAudit(context, request, caller, QStringLiteral("db.backup"),
                    QStringLiteral("备份数据库到 %1").arg(fileName));

        QJsonObject payload;
        payload.insert(QStringLiteral("file"), info.fileName());
        payload.insert(QStringLiteral("path"), info.absoluteFilePath());
        payload.insert(QStringLiteral("size"), QJsonValue(static_cast<double>(info.size())));
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/maintenance/purge-tokens"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const int removed = context.sessions->purgeExpiredTokens();
        recordAudit(context, request, caller, QStringLiteral("maintenance.purge_tokens"),
                    QStringLiteral("清理过期登录凭证 %1 条").arg(removed));

        QJsonObject payload;
        payload.insert(QStringLiteral("removed"), removed);
        return ov::ok(payload);
    });

    // ---------------- 集成出箱（WPS / 微信回执的待发队列） ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/integrations/outbox"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const int limit = parseLimitParam(request, 100, 500);
        if (limit < 0)
            return badRequest(QStringLiteral("limit 参数无效"));

        QVector<OutboxRow> rows;
        QString dbError;
        if (!context.integrations->pending(limit, &rows, &dbError))
            return internalError(dbError);

        QJsonArray array;
        for (const OutboxRow &row : rows) {
            QJsonObject item;
            item.insert(QStringLiteral("id"), QJsonValue(row.id));
            item.insert(QStringLiteral("topic"), row.topic);
            item.insert(QStringLiteral("status"), row.status);
            item.insert(QStringLiteral("attempts"), row.attempts);
            item.insert(QStringLiteral("lastError"), row.lastError);
            item.insert(QStringLiteral("createdAt"), row.createdAt);
            item.insert(QStringLiteral("payload"),
                        QJsonDocument::fromJson(row.payload.toUtf8()).object());
            array.append(item);
        }

        QJsonObject payload;
        payload.insert(QStringLiteral("entries"), array);
        payload.insert(QStringLiteral("total"), array.size());
        return ov::ok(payload);
    });
}

} // namespace ov
