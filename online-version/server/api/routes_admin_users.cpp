// ============================================================
// api/routes_admin_users.cpp
// 职责：接口分组：admin_users 相关端点（响应走协议 v2 包络）
// 接口：
//   GET /api/admin/users
//   POST /api/admin/users
//   PATCH /api/admin/users/:id
//   POST /api/admin/users/:id/password
//   DELETE /api/admin/users/:id
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#include "routes.h"

#include "api_common.h"
#include "api_context.h"
#include "db/repository.h"
#include "http/router.h"
#include "serialize.h"

#include <QJsonArray>
#include <QJsonObject>

namespace ov {

// ============================================================
// 后台用户管理：增删改、重置密码，以及"最后一个管理员"保护。
// ============================================================

void registerAdminUserRoutes(Router &router, ApiContext &context)
{
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/users"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        QVector<UserRow> rows;
        QString dbError;
        if (!context.repository->listUsers(&rows, &dbError))
            return internalError(dbError);

        QJsonArray array;
        for (const UserRow &row : rows)
            array.append(api::toJson(row));

        QJsonObject payload;
        payload.insert(QStringLiteral("users"), array);
        payload.insert(QStringLiteral("total"), array.size());
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/users"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        UserRow row;
        row.username = body.value(QStringLiteral("username")).toString().trimmed();
        row.displayName = body.value(QStringLiteral("displayName")).toString().trimmed();
        row.role = body.value(QStringLiteral("role")).toString(QStringLiteral("student"));
        row.studentId = static_cast<qint64>(
            body.value(QStringLiteral("studentId")).toDouble());
        const QString password = body.value(QStringLiteral("password")).toString();

        QString dbError;
        qint64 newId = 0;
        if (!context.repository->createUser(row, password, &newId, &dbError))
            return badRequest(dbError);

        recordAudit(context, request, caller, QStringLiteral("user.create"),
                    QStringLiteral("新增用户 %1（%2）").arg(row.username, row.role));

        row.id = newId;
        QJsonObject payload;
        payload.insert(QStringLiteral("user"), api::toJson(row));
        return ov::ok(payload);
    });

    router.add(QStringLiteral("PATCH"), QStringLiteral("/api/admin/users/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("用户 id 无效"));
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        UserRow row;
        QString dbError;
        if (!context.repository->userById(id, &row, &dbError))
            return notFoundResponse(QStringLiteral("用户不存在"));

        const QString previousRole = row.role;
        if (body.value(QStringLiteral("displayName")).isString())
            row.displayName = body.value(QStringLiteral("displayName")).toString().trimmed();
        if (body.value(QStringLiteral("role")).isString())
            row.role = body.value(QStringLiteral("role")).toString();
        // 绑定/解绑学生：studentId=0 表示解绑
        if (body.value(QStringLiteral("studentId")).isDouble())
            row.studentId = static_cast<qint64>(body.value(QStringLiteral("studentId")).toDouble());

        // 不允许把最后一个管理员降级，否则后台将永久锁死
        if (previousRole == QLatin1String("admin") && row.role != QLatin1String("admin")) {
            if (context.repository->countRole(QStringLiteral("admin"), &dbError) <= 1)
                return conflictResponse(QStringLiteral("至少需要保留一个管理员账号"));
        }

        if (!context.repository->updateUser(row, &dbError))
            return badRequest(dbError);

        recordAudit(context, request, caller, QStringLiteral("user.update"),
                    QStringLiteral("修改用户 %1（角色 %2）").arg(row.username, row.role));

        QJsonObject payload;
        payload.insert(QStringLiteral("user"), api::toJson(row));
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/users/:id/password"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("用户 id 无效"));
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const QString password = body.value(QStringLiteral("password")).toString();
        UserRow row;
        QString dbError;
        if (!context.repository->userById(id, &row, &dbError))
            return notFoundResponse(QStringLiteral("用户不存在"));
        if (!context.repository->setUserPassword(id, password, &dbError))
            return badRequest(dbError);

        recordAudit(context, request, caller, QStringLiteral("user.password"),
                    QStringLiteral("重置用户 %1 的密码").arg(row.username));
        return jsonOk();
    });

    router.add(QStringLiteral("DELETE"), QStringLiteral("/api/admin/users/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("用户 id 无效"));

        if (caller.user && id == caller.user->id)
            return conflictResponse(QStringLiteral("不能删除当前登录的账号"));

        UserRow row;
        QString dbError;
        if (!context.repository->userById(id, &row, &dbError))
            return notFoundResponse(QStringLiteral("用户不存在"));

        if (row.role == QLatin1String("admin")
            && context.repository->countRole(QStringLiteral("admin"), &dbError) <= 1) {
            return conflictResponse(QStringLiteral("至少需要保留一个管理员账号"));
        }

        if (!context.repository->deleteUser(id, &dbError))
            return internalError(dbError);

        recordAudit(context, request, caller, QStringLiteral("user.delete"),
                    QStringLiteral("删除用户 %1").arg(row.username));
        return jsonOk();
    });
}

} // namespace ov
