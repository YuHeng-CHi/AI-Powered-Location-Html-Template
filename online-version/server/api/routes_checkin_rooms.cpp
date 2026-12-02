// ============================================================
// routes_checkin_rooms.cpp · 教室（地理围栏）与机器凭证接口
// 从 routes_checkin.cpp 拆出，行为不变。
// ============================================================

#include "routes.h"

#include "api/api_context.h"
#include "api_common.h"
#include "auth/api_key.h"
#include "core/logging.h"
#include "csv.h"
#include "db/repository.h"
#include "domain/attendance_rules.h"
#include "domain/checkin.h"
#include "http/router.h"
#include "serialize.h"
#include "service/checkin_service.h"
#include "service/staging_service.h"
#include "service/integration_service.h"
#include "service/intent_parser.h"
#include "service/report_service.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <QRandomGenerator>


#include "routes_checkin_helpers.h"

namespace ov {

void registerCheckinRoomsRoutes(Router &router, ApiContext &context)
{
    // ---------------- 教室（地理围栏） ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/classrooms"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        QVector<ClassroomRow> rows;
        QString dbError;
        if (!context.repository->listClassrooms(&rows, &dbError))
            return internalError(dbError);

        QJsonArray array;
        for (const ClassroomRow &row : rows)
            array.append(api::toJson(row));

        QJsonObject payload;
        payload.insert(QStringLiteral("classrooms"), array);
        payload.insert(QStringLiteral("total"), array.size());
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/classrooms"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        ClassroomRow row;
        row.name = body.value(QStringLiteral("name")).toString().trimmed();
        row.latitude = body.value(QStringLiteral("latitude")).toDouble();
        row.longitude = body.value(QStringLiteral("longitude")).toDouble();
        row.radiusM = body.value(QStringLiteral("radiusM")).toInt(120);
        row.accuracyLimitM = body.value(QStringLiteral("accuracyLimitM")).toInt(50);
        row.note = body.value(QStringLiteral("note")).toString();

        QString dbError;
        qint64 newId = 0;
        if (!context.repository->createClassroom(row, &newId, &dbError))
            return conflictResponse(dbError);

        recordAudit(context, request, caller, QStringLiteral("classroom.create"),
                    QStringLiteral("新增教室 %1").arg(row.name));

        row.id = newId;
        QJsonObject payload;
        payload.insert(QStringLiteral("classroom"), api::toJson(row));
        return ov::ok(payload);
    });

    router.add(QStringLiteral("PATCH"), QStringLiteral("/api/admin/classrooms/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("教室 id 无效"));
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        ClassroomRow row;
        QString dbError;
        if (!context.repository->classroomById(id, &row, &dbError))
            return notFoundResponse(QStringLiteral("教室不存在"));

        if (body.value(QStringLiteral("name")).isString())
            row.name = body.value(QStringLiteral("name")).toString().trimmed();
        if (body.value(QStringLiteral("latitude")).isDouble())
            row.latitude = body.value(QStringLiteral("latitude")).toDouble();
        if (body.value(QStringLiteral("longitude")).isDouble())
            row.longitude = body.value(QStringLiteral("longitude")).toDouble();
        if (body.value(QStringLiteral("radiusM")).isDouble())
            row.radiusM = body.value(QStringLiteral("radiusM")).toInt();
        if (body.value(QStringLiteral("accuracyLimitM")).isDouble())
            row.accuracyLimitM = body.value(QStringLiteral("accuracyLimitM")).toInt();
        if (body.value(QStringLiteral("note")).isString())
            row.note = body.value(QStringLiteral("note")).toString();

        if (!context.repository->updateClassroom(row, &dbError))
            return conflictResponse(dbError);

        recordAudit(context, request, caller, QStringLiteral("classroom.update"),
                    QStringLiteral("修改教室 %1").arg(row.name));

        QJsonObject payload;
        payload.insert(QStringLiteral("classroom"), api::toJson(row));
        return ov::ok(payload);
    });

    router.add(QStringLiteral("DELETE"), QStringLiteral("/api/admin/classrooms/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("教室 id 无效"));

        QString dbError;
        if (!context.repository->deleteClassroom(id, &dbError))
            return internalError(dbError);
        recordAudit(context, request, caller, QStringLiteral("classroom.delete"),
                    QStringLiteral("删除教室 #%1").arg(QString::number(id)));
        return jsonOk();
    });

    // ---------------- 机器凭证 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/clients"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        QVector<ApiClientRow> rows;
        QString dbError;
        if (!context.repository->listApiClients(&rows, &dbError))
            return internalError(dbError);

        QJsonArray array;
        for (const ApiClientRow &row : rows)
            array.append(api::toJson(row));

        QJsonObject payload;
        payload.insert(QStringLiteral("clients"), array);
        payload.insert(QStringLiteral("total"), array.size());
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/clients"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const QString name = body.value(QStringLiteral("name")).toString().trimmed();
        const QString scopes = body.value(QStringLiteral("scopes")).toString();
        const QString boundIp = body.value(QStringLiteral("boundIp")).toString();

        const QString plainKey = auth::generateApiKey();
        QString dbError;
        qint64 newId = 0;
        if (!context.repository->createApiClient(name, scopes, boundIp, auth::hashApiKey(plainKey),
                                                 &newId, &dbError)) {
            return conflictResponse(dbError);
        }

        recordAudit(context, request, caller, QStringLiteral("client.create"),
                    QStringLiteral("创建机器凭证 %1（scopes=%2）").arg(name, scopes));

        QJsonObject payload;
        payload.insert(QStringLiteral("id"), QJsonValue(newId));
        // 明文只在这里返回一次，服务端只存哈希
        payload.insert(QStringLiteral("apiKey"), plainKey);
        payload.insert(QStringLiteral("scopes"), scopes);
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/clients/:id/rotate"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("凭证 id 无效"));

        ApiClientRow row;
        QString dbError;
        if (!context.repository->apiClientById(id, &row, &dbError))
            return notFoundResponse(QStringLiteral("凭证不存在"));

        // 轮换 = 吊销旧凭证 + 新建同名凭证
        if (!context.repository->revokeApiClient(id, true, &dbError))
            return internalError(dbError);
        const QString plainKey = auth::generateApiKey();
        qint64 newId = 0;
        if (!context.repository->createApiClient(row.name, row.scopes, row.boundIp,
                                                 auth::hashApiKey(plainKey), &newId, &dbError)) {
            return internalError(dbError);
        }

        recordAudit(context, request, caller, QStringLiteral("client.rotate"),
                    QStringLiteral("轮换机器凭证 %1").arg(row.name));

        QJsonObject payload;
        payload.insert(QStringLiteral("id"), QJsonValue(newId));
        payload.insert(QStringLiteral("apiKey"), plainKey);
        return ov::ok(payload);
    });

    router.add(QStringLiteral("DELETE"), QStringLiteral("/api/admin/clients/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("凭证 id 无效"));

        QString dbError;
        if (!context.repository->deleteApiClient(id, &dbError))
            return internalError(dbError);
        recordAudit(context, request, caller, QStringLiteral("client.delete"),
                    QStringLiteral("删除机器凭证 #%1").arg(QString::number(id)));
        return jsonOk();
    });

    // ---------------- WPS 表单（多表单 CRUD）----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/wps/forms"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QVector<WpsFormRow> forms;
        QString dbError;
        if (!context.repository->listWpsForms(&forms, &dbError))
            return internalError(dbError);
        const QString publicBase = context.repository->setting(QStringLiteral("wps.publicBase"));

        QJsonArray items;
        for (const WpsFormRow &form : forms) {
            WpsFormRow copy = form;
            copy.pendingCount = context.repository->countStagingPending(form.id, &dbError);
            QJsonObject item;
            item.insert(QStringLiteral("id"), QJsonValue(copy.id));
            item.insert(QStringLiteral("name"), copy.name);
            item.insert(QStringLiteral("token"), copy.token);
            const QString path = QStringLiteral("/api/integrations/wps/webhook/") + copy.token;
            item.insert(QStringLiteral("path"), path);
            item.insert(QStringLiteral("url"),
                        publicBase.isEmpty() ? QString() : publicBase + path);
            // A 方案：令牌在路径里，末尾 ?bind_code= 由用户补 WPS 弹窗里的数字
            const QString bindPath = path + QStringLiteral("?bind_code=");
            item.insert(QStringLiteral("bindPath"), bindPath);
            item.insert(QStringLiteral("bindUrl"),
                        publicBase.isEmpty() ? QString() : publicBase + bindPath);
            item.insert(QStringLiteral("targetSessionId"), QJsonValue(copy.targetSessionId));
            // 绿灯 = Free（未定向）；黄灯 = 已重定向
            item.insert(QStringLiteral("state"),
                        copy.targetSessionId > 0 ? QStringLiteral("bound") : QStringLiteral("free"));
            item.insert(QStringLiteral("pending"), copy.pendingCount);
            item.insert(QStringLiteral("lastPushAt"), copy.lastPushAt);
            item.insert(QStringLiteral("lastBindAt"), copy.lastBindAt);
            item.insert(QStringLiteral("createdAt"), copy.createdAt);
            items.append(item);
        }
        QJsonObject payload;
        payload.insert(QStringLiteral("items"), items);
        payload.insert(QStringLiteral("count"), items.size());
        payload.insert(QStringLiteral("publicBase"), publicBase);
        return jsonOk(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/wps/forms"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        QByteArray raw(24, 0);
        for (int i = 0; i < raw.size(); ++i)
            raw[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
        const QString token = QString::fromLatin1(raw.toHex());
        QString dbError;

        // 前端可以顺手把公网域名带上来（网页端拿不到隧道状态，由用户手填）
        if (body.contains(QStringLiteral("baseUrl"))) {
            QString base = body.value(QStringLiteral("baseUrl")).toString().trimmed();
            while (base.endsWith(QLatin1Char('/')))
                base.chop(1);
            if (!context.repository->setSetting(QStringLiteral("wps.publicBase"), base, &dbError))
                return internalError(dbError);
        }
        qint64 newId = 0;
        if (!context.repository->createWpsForm(
                body.value(QStringLiteral("name")).toString().trimmed(), token, &newId, &dbError))
            return internalError(dbError);

        recordAudit(context, request, caller, QStringLiteral("wps.form.create"),
                    QStringLiteral("新增 WPS 表单 #%1").arg(newId));
        const QString publicBase = context.repository->setting(QStringLiteral("wps.publicBase"));
        const QString path = QStringLiteral("/api/integrations/wps/webhook/") + token;
        QJsonObject payload;
        payload.insert(QStringLiteral("id"), QJsonValue(newId));
        payload.insert(QStringLiteral("token"), token);
        payload.insert(QStringLiteral("path"), path);
        payload.insert(QStringLiteral("url"), publicBase.isEmpty() ? QString() : publicBase + path);
        const QString bindPath = path + QStringLiteral("?bind_code=");
        payload.insert(QStringLiteral("bindPath"), bindPath);
        payload.insert(QStringLiteral("bindUrl"),
                       publicBase.isEmpty() ? QString() : publicBase + bindPath);
        payload.insert(QStringLiteral("publicBase"), publicBase);
        return jsonOk(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/wps/public-base"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;
        QString base = body.value(QStringLiteral("baseUrl")).toString().trimmed();
        while (base.endsWith(QLatin1Char('/')))
            base.chop(1);
        QString dbError;
        if (!context.repository->setSetting(QStringLiteral("wps.publicBase"), base, &dbError))
            return internalError(dbError);
        return jsonOk();
    });

    router.add(QStringLiteral("PATCH"), QStringLiteral("/api/admin/wps/forms/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        WpsFormRow form;
        QString dbError;
        if (id < 0 || !context.repository->wpsFormById(id, &form, &dbError))
            return notFoundResponse(QStringLiteral("表单不存在"));
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const QString name = body.contains(QStringLiteral("name"))
            ? body.value(QStringLiteral("name")).toString().trimmed()
            : form.name;
        const qint64 target = body.contains(QStringLiteral("targetSessionId"))
            ? static_cast<qint64>(body.value(QStringLiteral("targetSessionId")).toDouble())
            : form.targetSessionId;

        const int pending = context.repository->countStagingPending(id, &dbError);
        // 定向时暂存池里有东西：必须先问用户「要不要把它们输出到新场次」
        if (target > 0 && target != form.targetSessionId && pending > 0
            && !body.contains(QStringLiteral("moveStaging"))) {
            QJsonObject ask;
            ask.insert(QStringLiteral("needsDecision"), true);
            ask.insert(QStringLiteral("pending"), pending);
            ask.insert(QStringLiteral("message"),
                       QStringLiteral("暂存池还有 %1 条记录，是否一同输出到该场次？").arg(pending));
            return jsonOk(ask);
        }
        const bool moveStaging =
            body.value(QStringLiteral("moveStaging")).toBool(false);

        if (!context.repository->updateWpsForm(id, name, target, &dbError))
            return internalError(dbError);

        int moved = 0;
        if (moveStaging && target > 0)
            moved = context.staging->archive({}, target, caller.describe(), request.peerAddress,
                                             &dbError);
        QJsonObject ok;
        ok.insert(QStringLiteral("moved"), moved);
        return jsonOk(ok);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/wps/forms/:id/clear-target"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        WpsFormRow form;
        QString dbError;
        if (id < 0 || !context.repository->wpsFormById(id, &form, &dbError))
            return notFoundResponse(QStringLiteral("表单不存在"));
        if (!context.repository->updateWpsForm(id, form.name, 0, &dbError))
            return internalError(dbError);
        recordAudit(context, request, caller, QStringLiteral("wps.form.clear"),
                    QStringLiteral("解除表单 #%1 的定向").arg(id));
        return jsonOk();
    });

    router.add(QStringLiteral("DELETE"), QStringLiteral("/api/admin/wps/forms/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        QString dbError;
        if (id < 0 || !context.repository->deleteWpsForm(id, &dbError))
            return internalError(dbError);
        recordAudit(context, request, caller, QStringLiteral("wps.form.delete"),
                    QStringLiteral("删除 WPS 表单 #%1（令牌立即失效）").arg(id));
        return jsonOk();
    });

}

} // namespace ov
