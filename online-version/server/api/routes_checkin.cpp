// ============================================================
// routes_checkin.cpp · 统一签到入口 / 事件流 / 能力矩阵 / 身份绑定
// 教室与 WPS 相关接口已拆分到：
//   routes_checkin_rooms.cpp、routes_checkin_wps.cpp
// 共用工具在 routes_checkin_helpers.{h,cpp}。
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

// ============================================================
// 签到相关接口：统一入口、事件流、教室、机器凭证、身份绑定、集成回调。
// 详见 docs/API-DESIGN.md。
// ============================================================

void registerCheckinRoutes(Router &router, ApiContext &context)
{
    registerCheckinRoomsRoutes(router, context);
    registerCheckinWpsRoutes(router, context);

    // ---------------- 统一签到入口 ----------------
    router.add(QStringLiteral("POST"), QStringLiteral("/api/checkin"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAuth(caller, &error))
            return error;

        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        checkin::Request checkinRequest = buildCheckinRequest(body);
        // 只有管理员可以强制覆盖策略；机器凭证也可以（Bot 续传等场景），但必须显式带 scope
        if (checkinRequest.force && !caller.isAdmin()
            && !caller.hasScope(QStringLiteral("checkin:force"))) {
            return HttpResponse::error(403, QStringLiteral("scope_denied"),
                                       QStringLiteral("缺少强制签到权限"));
        }

        const checkin::Result result = context.checkin->submit(
            checkinRequest, caller.describe(), request.peerAddress);

        if (result.outcome == checkin::Outcome::Rejected)
            return policyRejection(result);
        return jsonOk(checkinResultJson(result));
    });

    // ---------------- 签到事件流 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/checkin/events"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const int limit = parseLimitParam(request, 100, 500);
        if (limit < 0)
            return badRequest(QStringLiteral("limit 参数无效"));
        const int offset = parseOffsetParam(request);

        bool ok = false;
        const qint64 sessionId = request.queryValue(QStringLiteral("sessionId")).toLongLong(&ok);
        const QString channel = request.queryValue(QStringLiteral("channel"));
        const QString resultFilter = request.queryValue(QStringLiteral("result"));

        QVector<CheckinEventRow> rows;
        int total = 0;
        QString dbError;
        if (!context.repository->listCheckinEvents(ok ? sessionId : 0, channel, resultFilter, limit,
                                                   offset, &rows, &total, &dbError)) {
            return internalError(dbError);
        }

        QJsonArray array;
        for (const CheckinEventRow &row : rows)
            array.append(api::toJson(row));

        QJsonObject payload;
        payload.insert(QStringLiteral("events"), array);
        payload.insert(QStringLiteral("total"), total);
        payload.insert(QStringLiteral("limit"), limit);
        payload.insert(QStringLiteral("offset"), offset);
        return ov::ok(payload);
    });

    // ---------------- 渠道能力矩阵（给前端/运维看的自描述） ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/checkin/sources"),
               [](const HttpRequest &) -> HttpResponse {
        const auto describe = [](const char *name, bool ready, const QString &needs) {
            QJsonObject item;
            item.insert(QStringLiteral("channel"), QString::fromUtf8(name));
            item.insert(QStringLiteral("ready"), ready);
            item.insert(QStringLiteral("requires"), needs);
            return item;
        };
        QJsonArray sources;
        sources.append(describe("manual", true, QStringLiteral("登录用户")));
        sources.append(describe("geo", true,
                                QStringLiteral("教室围栏 + 签到时间窗 + 浏览器定位")));
        sources.append(describe("wechat", false,
                                QStringLiteral("企业微信/公众号回调 + 身份绑定")));
        sources.append(describe("wps", false, QStringLiteral("WPS 开放平台应用凭证")));

        QJsonObject payload;
        payload.insert(QStringLiteral("sources"), sources);
        payload.insert(QStringLiteral("intentActions"),
                       QJsonArray({QStringLiteral("checkin"), QStringLiteral("leave"),
                                   QStringLiteral("query"), QStringLiteral("none")}));
        return ov::ok(payload);
    });

    // ---------------- 身份绑定 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/identities"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        QVector<IdentityRow> rows;
        QString dbError;
        if (!context.repository->listIdentities(
                request.queryValue(QStringLiteral("channel")), &rows, &dbError)) {
            return internalError(dbError);
        }

        QJsonArray array;
        for (const IdentityRow &row : rows) {
            QJsonObject item = api::toJson(row);
            StudentRow student;
            if (context.repository->studentById(row.studentId, &student, nullptr))
                item.insert(QStringLiteral("studentName"), student.name);
            array.append(item);
        }

        QJsonObject payload;
        payload.insert(QStringLiteral("identities"), array);
        payload.insert(QStringLiteral("total"), array.size());
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/identities"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const QString channel = body.value(QStringLiteral("channel")).toString();
        const QString externalId = body.value(QStringLiteral("externalId")).toString();
        const qint64 studentId = static_cast<qint64>(
            body.value(QStringLiteral("studentId")).toDouble());

        QString dbError;
        qint64 newId = 0;
        if (!context.repository->upsertIdentity(channel, externalId, studentId, &newId,
                                                &dbError)) {
            return badRequest(dbError);
        }

        recordAudit(context, request, caller, QStringLiteral("identity.upsert"),
                    QStringLiteral("绑定 %1:%2 → 学生 #%3")
                        .arg(channel, externalId, QString::number(studentId)));
        return jsonOk();
    });

    router.add(QStringLiteral("DELETE"), QStringLiteral("/api/admin/identities/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("绑定 id 无效"));

        QString dbError;
        if (!context.repository->deleteIdentity(id, &dbError))
            return internalError(dbError);
        recordAudit(context, request, caller, QStringLiteral("identity.delete"),
                    QStringLiteral("解除身份绑定 #%1").arg(QString::number(id)));
        return jsonOk();
    });

}

} // namespace ov
