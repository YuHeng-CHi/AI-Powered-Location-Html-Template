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
#include "service/checkin_pass.h"
#include "service/checkin_service.h"
#include "service/integration_service.h"
#include "service/intent_parser.h"
#include "service/report_service.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>

namespace ov {

namespace {

/// 请求体 → 渠道无关的签到请求。
checkin::Request buildCheckinRequest(const QJsonObject &body)
{
    checkin::Request request;
    request.channel = checkin::channelFromName(body.value(QStringLiteral("channel")).toString());

    const QJsonObject target = body.value(QStringLiteral("target")).toObject();
    request.sessionId = static_cast<qint64>(target.value(QStringLiteral("sessionId")).toDouble());
    const QJsonObject session = target.value(QStringLiteral("session")).toObject();
    request.sessionDate = session.value(QStringLiteral("date")).toString();
    request.sessionCourse = session.value(QStringLiteral("course")).toString();

    const QJsonObject student = target.value(QStringLiteral("student")).toObject();
    request.studentId = static_cast<qint64>(student.value(QStringLiteral("studentId")).toDouble());
    request.studentNo = student.value(QStringLiteral("studentNo")).toString();
    request.channelUserId = student.value(QStringLiteral("channelUserId")).toString();

    if (body.value(QStringLiteral("status")).isString())
        request.status = body.value(QStringLiteral("status")).toString();
    if (body.value(QStringLiteral("occurredAt")).isString()) {
        request.occurredAt = QDateTime::fromString(
            body.value(QStringLiteral("occurredAt")).toString(), Qt::ISODate);
    }
    if (body.value(QStringLiteral("confidence")).isDouble())
        request.confidence = body.value(QStringLiteral("confidence")).toDouble();
    request.idempotencyKey = body.value(QStringLiteral("idempotencyKey")).toString();
    request.evidence = body.value(QStringLiteral("evidence")).toObject();
    request.force = body.value(QStringLiteral("force")).toBool(false);
    return request;
}

QJsonObject checkinResultJson(const checkin::Result &result)
{
    QJsonObject payload;
    payload.insert(QStringLiteral("duplicate"),
                   result.outcome == checkin::Outcome::Duplicate);
    payload.insert(QStringLiteral("outcome"), checkin::outcomeName(result.outcome));
    payload.insert(QStringLiteral("message"), result.message);
    payload.insert(QStringLiteral("event"), api::toJson(result.event));
    if (result.session.id > 0)
        payload.insert(QStringLiteral("session"), api::toJson(result.session));
    if (result.attendance.studentId > 0) {
        QJsonObject attendance;
        attendance.insert(QStringLiteral("studentId"), QJsonValue(result.attendance.studentId));
        attendance.insert(QStringLiteral("name"), result.attendance.name);
        attendance.insert(QStringLiteral("status"), result.attendance.status);
        payload.insert(QStringLiteral("attendance"), attendance);
    }
    return payload;
}

HttpResponse policyRejection(const checkin::Result &result)
{
    QJsonObject payload;
    payload.insert(QStringLiteral("reason"), result.reason);
    payload.insert(QStringLiteral("message"), result.message);
    payload.insert(QStringLiteral("event"), api::toJson(result.event));
    QJsonObject object;
    object.insert(QStringLiteral("ok"), false);
    object.insert(QStringLiteral("error"), QStringLiteral("policy_rejected"));
    object.insert(QStringLiteral("message"), result.message);
    object.insert(QStringLiteral("details"), payload);
    return HttpResponse::json(422, object);
}

/// 微信回调验签：sha256(token + timestamp + nonce + body)。
bool verifyWechatSignature(const QString &token, const QString &timestamp, const QString &nonce,
                           const QByteArray &body, const QString &signature)
{
    if (token.isEmpty() || signature.isEmpty() || timestamp.isEmpty())
        return false;
    const QByteArray raw = (token + timestamp + nonce).toUtf8() + body;
    const QString expected =
        QString::fromLatin1(QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex());
    return expected.compare(signature, Qt::CaseInsensitive) == 0;
}

} // namespace

// ============================================================
// 签到相关接口：统一入口、事件流、教室、机器凭证、身份绑定、集成回调。
// 详见 docs/API-DESIGN.md。
// ============================================================

void registerCheckinRoutes(Router &router, ApiContext &context)
{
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
        return jsonOk(payload);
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
        return jsonOk(payload);
    });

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
        return jsonOk(payload);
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
        return jsonOk(payload);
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
        return jsonOk(payload);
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
        return jsonOk(payload);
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
        return jsonOk(payload);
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
        return jsonOk(payload);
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
        return jsonOk(payload);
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

    // ---------------- 微信回调（契约已定，待凭证） ----------------
    router.add(QStringLiteral("POST"), QStringLiteral("/api/integrations/wechat/webhook"),
               [context](const HttpRequest &request) -> HttpResponse {
        const QString token =
            context.repository->setting(QStringLiteral("wechat.token"), QString());
        if (token.isEmpty()) {
            return HttpResponse::error(
                501, QStringLiteral("not_implemented"),
                QStringLiteral("尚未配置 wechat.token；微信回调契约见 docs/API-DESIGN.md 第 4 节"));
        }
        if (!verifyWechatSignature(token,
                                   request.header(QStringLiteral("x-timestamp")),
                                   request.header(QStringLiteral("x-nonce")), request.body,
                                   request.header(QStringLiteral("x-signature")))) {
            return HttpResponse::error(401, QStringLiteral("invalid_signature"),
                                       QStringLiteral("回调签名校验失败"));
        }

        QJsonObject body;
        HttpResponse parseError;
        if (!parseJsonObject(request, &body, &parseError))
            return parseError;

        const QString msgId = body.value(QStringLiteral("msgId")).toString();
        const QString openId = body.value(QStringLiteral("openId")).toString();
        const QString text = body.value(QStringLiteral("text")).toString();

        const intent::Intent parsed = intent::parseRuleBased(text);

        QJsonObject reply;
        reply.insert(QStringLiteral("msgId"), msgId);
        reply.insert(QStringLiteral("openId"), openId);

        if (parsed.action == QLatin1String("checkin")
            || parsed.action == QLatin1String("leave")) {
            checkin::Request checkinRequest;
            checkinRequest.channel = checkin::Channel::Wechat;
            checkinRequest.channelUserId = openId;
            checkinRequest.status = parsed.status;
            checkinRequest.confidence = parsed.confidence;
            checkinRequest.idempotencyKey = QStringLiteral("wx:") + msgId;
            QJsonObject evidence;
            evidence.insert(QStringLiteral("text"), text);
            evidence.insert(QStringLiteral("groupId"),
                            body.value(QStringLiteral("groupId")).toString());
            evidence.insert(QStringLiteral("intentAction"), parsed.action);
            checkinRequest.evidence = evidence;

            const checkin::Result result =
                context.checkin->submit(checkinRequest, QStringLiteral("wechat"), request.peerAddress);
            reply.insert(QStringLiteral("ok"), result.outcome != checkin::Outcome::Rejected);
            reply.insert(QStringLiteral("message"), result.message);
            reply.insert(QStringLiteral("reason"), result.reason);
        } else {
            reply.insert(QStringLiteral("ok"), false);
            reply.insert(QStringLiteral("message"),
                         QStringLiteral("没听懂这条消息，回复「签到」或「请假」"));
        }

        // 回执走出箱异步推送，回调本身立即 200（微信要求 5 秒内响应）
        QString outboxError;
        context.integrations->enqueue(IntegrationService::topicWechatReply(), reply, &outboxError);

        QJsonObject payload;
        payload.insert(QStringLiteral("msgId"), msgId);
        payload.insert(QStringLiteral("queued"), true);
        return jsonOk(payload);
    });

    // ---------------- WPS 文档导入 / 导出（规范化表格） ----------------
    router.add(QStringLiteral("POST"), QStringLiteral("/api/integrations/wps/import"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireScope(caller, QStringLiteral("wps:pull"), &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const QString kind = body.value(QStringLiteral("kind")).toString(QStringLiteral("sessions"));
        QJsonArray rows;
        if (kind == QLatin1String("students")) {
            const QVector<QStringList> fields = {
                headerAliases({"studentNo", "学号"}),
                headerAliases({"name", "姓名"}),
            };
            if (!extractRows(body, fields, &rows, &error))
                return error;
            int inserted = 0;
            int updated = 0;
            QString dbError;
            if (!context.repository->importStudents(rows, &inserted, &updated, &dbError))
                return badRequest(dbError);
            QJsonObject payload;
            payload.insert(QStringLiteral("kind"), kind);
            payload.insert(QStringLiteral("inserted"), inserted);
            payload.insert(QStringLiteral("updated"), updated);
            return jsonOk(payload);
        }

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
        if (!extractRows(body, fields, &rows, &error))
            return error;

        int inserted = 0;
        int updated = 0;
        QString dbError;
        if (!context.repository->importSessions(rows, &inserted, &updated, &dbError))
            return badRequest(dbError);

        recordAudit(context, request, caller, QStringLiteral("wps.import"),
                    QStringLiteral("WPS 文档导入场次 %1 条").arg(rows.size()));

        QJsonObject payload;
        payload.insert(QStringLiteral("kind"), QStringLiteral("sessions"));
        payload.insert(QStringLiteral("inserted"), inserted);
        payload.insert(QStringLiteral("updated"), updated);
        payload.insert(QStringLiteral("documentId"),
                       body.value(QStringLiteral("documentId")).toString());
        return jsonOk(payload);
    });

    router.add(QStringLiteral("GET"), QStringLiteral("/api/integrations/wps/export"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAuth(caller, &error))
            return error;

        QJsonObject report;
        QString buildError;
        if (!context.report->build(&report, &buildError))
            return internalError(buildError);

        QJsonArray sessionRows;
        for (const QJsonValue &value : report.value(QStringLiteral("sessions")).toArray()) {
            const QJsonObject object = value.toObject();
            sessionRows.append(QJsonArray({object.value(QStringLiteral("dateIso")).toString(),
                                           object.value(QStringLiteral("course")).toString(),
                                           object.value(QStringLiteral("present")).toInt(),
                                           object.value(QStringLiteral("rate")).toDouble()}));
        }

        QJsonArray studentRows;
        for (const QJsonValue &value : report.value(QStringLiteral("students")).toArray()) {
            const QJsonObject object = value.toObject();
            studentRows.append(QJsonArray({object.value(QStringLiteral("studentNo")).toString(),
                                           object.value(QStringLiteral("name")).toString(),
                                           object.value(QStringLiteral("checkins")).toInt(),
                                           object.value(QStringLiteral("rate")).toDouble()}));
        }

        QJsonArray sheets;
        QJsonObject sessionSheet;
        sessionSheet.insert(QStringLiteral("name"), QStringLiteral("场次"));
        sessionSheet.insert(QStringLiteral("headers"),
                            QJsonArray({QStringLiteral("日期"), QStringLiteral("课程"),
                                        QStringLiteral("实到"), QStringLiteral("出勤率")}));
        sessionSheet.insert(QStringLiteral("rows"), sessionRows);
        sheets.append(sessionSheet);

        QJsonObject studentSheet;
        studentSheet.insert(QStringLiteral("name"), QStringLiteral("学生"));
        studentSheet.insert(QStringLiteral("headers"),
                            QJsonArray({QStringLiteral("学号"), QStringLiteral("姓名"),
                                        QStringLiteral("签到"), QStringLiteral("出勤率")}));
        studentSheet.insert(QStringLiteral("rows"), studentRows);
        sheets.append(studentSheet);

        QJsonObject payload;
        payload.insert(QStringLiteral("generatedAt"), QDateTime::currentDateTime().toString(Qt::ISODate));
        payload.insert(QStringLiteral("sheets"), sheets);
        return jsonOk(payload);
    });

    // ============================================================
    // 一次性签到口令 + 扫码签到
    //   教师端：POST /api/admin/sessions/:id/checkin-pass  拿口令与过期时间
    //   学生端：GET  /api/public/checkin-pass?s=&e=&k=      校验并取场次信息
    //   学生端：POST /api/public/checkin-pass               提交签到
    // 口令是无状态的（见 service/checkin_pass.h），不建表、不清理。
    // ============================================================
    router.add(QStringLiteral("POST"),
               QStringLiteral("/api/admin/sessions/:id/checkin-pass"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const qint64 sessionId = request.pathParamInt("id");
        SessionRow session;
        QString dbError;
        if (sessionId <= 0 || !context.repository->sessionById(sessionId, &session, &dbError))
            return badRequest(QStringLiteral("场次不存在"));

        QJsonObject body;
        if (!request.body.isEmpty() && !parseJsonObject(request, &body, &error))
            return error;

        int ttl = 300;
        if (body.value(QStringLiteral("ttlSeconds")).isDouble())
            ttl = body.value(QStringLiteral("ttlSeconds")).toInt();
        ttl = qBound(30, ttl, 7200);

        const qint64 expiresAt = QDateTime::currentSecsSinceEpoch() + ttl;
        QJsonObject payload;
        payload.insert(QStringLiteral("sessionId"), QJsonValue(sessionId));
        payload.insert(QStringLiteral("code"), service::CheckinPass::issue(sessionId, expiresAt));
        payload.insert(QStringLiteral("expiresAt"), QJsonValue(expiresAt));
        payload.insert(QStringLiteral("ttlSeconds"), ttl);
        payload.insert(QStringLiteral("date"), session.date);
        payload.insert(QStringLiteral("course"), session.course);
        return jsonOk(payload);
    });

    router.add(QStringLiteral("GET"), QStringLiteral("/api/public/checkin-pass"),
               [context](const HttpRequest &request) -> HttpResponse {
        const qint64 sessionId = request.queryValue(QStringLiteral("s")).toLongLong();
        const qint64 expiresAt = request.queryValue(QStringLiteral("e")).toLongLong();
        const QString code = request.queryValue(QStringLiteral("k")).trimmed().toUpper();

        if (sessionId <= 0 || expiresAt <= 0)
            return badRequest(QStringLiteral("签到链接不完整"));
        if (expiresAt < QDateTime::currentSecsSinceEpoch())
            return HttpResponse::error(410, QStringLiteral("pass_expired"),
                                       QStringLiteral("这个签到二维码已过期，请让老师重新生成"));
        if (!service::CheckinPass::verify(sessionId, expiresAt, code))
            return HttpResponse::error(403, QStringLiteral("pass_invalid"),
                                       QStringLiteral("签到口令无效"));

        SessionRow session;
        QString dbError;
        if (!context.repository->sessionById(sessionId, &session, &dbError))
            return HttpResponse::error(410, QStringLiteral("pass_expired"),
                                       QStringLiteral("场次已不存在"));

        QJsonObject out;
        QJsonObject info;
        info.insert(QStringLiteral("id"), QJsonValue(sessionId));
        info.insert(QStringLiteral("date"), session.date);
        info.insert(QStringLiteral("course"), session.course);
        out.insert(QStringLiteral("session"), info);
        out.insert(QStringLiteral("expiresAt"), QJsonValue(expiresAt));
        out.insert(QStringLiteral("expiresInSeconds"),
                   QJsonValue(expiresAt - QDateTime::currentSecsSinceEpoch()));
        return jsonOk(out);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/public/checkin-pass"),
               [context](const HttpRequest &request) -> HttpResponse {
        QJsonObject body;
        HttpResponse error;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const qint64 sessionId = static_cast<qint64>(body.value(QStringLiteral("s")).toDouble());
        const qint64 expiresAt = static_cast<qint64>(body.value(QStringLiteral("e")).toDouble());
        const QString code = body.value(QStringLiteral("k")).toString().trimmed().toUpper();
        const QString studentNo = body.value(QStringLiteral("studentNo")).toString().trimmed();

        if (sessionId <= 0 || expiresAt <= 0 || code.isEmpty())
            return badRequest(QStringLiteral("签到链接不完整"));
        if (studentNo.isEmpty())
            return badRequest(QStringLiteral("请填写学号"));
        if (expiresAt < QDateTime::currentSecsSinceEpoch())
            return HttpResponse::error(410, QStringLiteral("pass_expired"),
                                       QStringLiteral("这个签到二维码已过期，请让老师重新生成"));
        if (!service::CheckinPass::verify(sessionId, expiresAt, code))
            return HttpResponse::error(403, QStringLiteral("pass_invalid"),
                                       QStringLiteral("签到口令无效"));

        checkin::Request checkinRequest;
        checkinRequest.channel = checkin::Channel::Manual;
        checkinRequest.sessionId = sessionId;
        checkinRequest.studentNo = studentNo;
        checkinRequest.status = QStringLiteral("present");

        QJsonObject evidence;
        evidence.insert(QStringLiteral("source"), QStringLiteral("qr-pass"));
        evidence.insert(QStringLiteral("passExpiresAt"), QJsonValue(expiresAt));
        evidence.insert(QStringLiteral("userAgent"),
                        request.header(QStringLiteral("user-agent")).left(80));
        checkinRequest.evidence = evidence;

        const checkin::Result result = context.checkin->submit(
            checkinRequest, QStringLiteral("扫码签到"), request.peerAddress);

        if (result.outcome == checkin::Outcome::Rejected)
            return policyRejection(result);
        return jsonOk(checkinResultJson(result));
    });
}

} // namespace ov
