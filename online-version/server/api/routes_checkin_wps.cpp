// ============================================================
// routes_checkin_wps.cpp · WPS 表单管理 / 暂存池 / 微信回调 / 文档导入导出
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

void registerCheckinWpsRoutes(Router &router, ApiContext &context)
{
    // ---------------- WPS 表单管理 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/wps/status"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        // 待归档数 + 最近推送时间
        QVector<StagingRow> pending;
        QString dbError;
        context.repository->listStaging(300, true, &pending, &dbError);
        QDateTime lastPush;
        bool hasPush = false;
        context.repository->latestStagingPush(&lastPush, &hasPush, &dbError);

        const QString token = context.repository->setting(QStringLiteral("wps.webhookToken"));
        const QString target = context.repository->setting(QStringLiteral("wps.sessionId"));

        QJsonObject payload;
        payload.insert(QStringLiteral("formName"),
                       context.repository->setting(QStringLiteral("wps.formName"),
                                                   QStringLiteral("WPS 签到表单")));
        payload.insert(QStringLiteral("configured"), !token.isEmpty());
        payload.insert(QStringLiteral("bound"), !context.repository->setting(
                                                   QStringLiteral("wps.lastBindAt")).isEmpty());
        payload.insert(QStringLiteral("lastBindAt"),
                       context.repository->setting(QStringLiteral("wps.lastBindAt")));
        payload.insert(QStringLiteral("lastPushAt"),
                       hasPush ? lastPush.toString(Qt::ISODate) : QString());
        payload.insert(QStringLiteral("pending"), pending.size());
        payload.insert(QStringLiteral("targetSessionId"),
                       target.isEmpty() ? 0 : target.toLongLong());
        const int idleMinutes = context.staging ? context.staging->idleMinutes() : 30;
        const qint64 targetId = target.isEmpty() ? 0 : target.toLongLong();
        const bool idle = hasPush
            && lastPush.secsTo(QDateTime::currentDateTime()) >= static_cast<qint64>(idleMinutes) * 60;
        // Free：已经空闲到期，但还没有定向场次——保持未归属，等老师指定
        payload.insert(QStringLiteral("idle"), idle && targetId <= 0);
        payload.insert(QStringLiteral("idleMinutes"), idleMinutes);
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/wps/config"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        QString dbError;
        if (body.contains(QStringLiteral("formName"))) {
            if (!context.repository->setSetting(QStringLiteral("wps.formName"),
                                                body.value(QStringLiteral("formName")).toString().trimmed(),
                                                &dbError))
                return internalError(dbError);
        }
        if (body.contains(QStringLiteral("targetSessionId"))) {
            const qint64 id = static_cast<qint64>(body.value(QStringLiteral("targetSessionId")).toDouble());
            if (!context.repository->setSetting(QStringLiteral("wps.sessionId"),
                                                id > 0 ? QString::number(id) : QString(), &dbError))
                return internalError(dbError);
        }
        recordAudit(context, request, caller, QStringLiteral("wps.config"),
                    QStringLiteral("更新 WPS 表单命名/定向"));
        return jsonOk();
    });

    // ---------------- WPS 暂存池 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/staging"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        if (!context.staging || !context.repository)
            return internalError(QStringLiteral("暂存服务未装配"));

        const bool onlyPending = request.queryValue(QStringLiteral("only")) != QLatin1String("all");
        const int limit = request.queryValue(QStringLiteral("limit")).toInt();
        const qint64 formFilter =
            request.queryValue(QStringLiteral("formId")).toLongLong();
        QVector<StagingRow> rows;
        QString dbError;
        if (!context.repository->listStaging(limit > 0 ? limit : 100, onlyPending, &rows, &dbError))
            return internalError(dbError);
        if (formFilter > 0) {
            QVector<StagingRow> filtered;
            for (const StagingRow &row : rows) {
                if (row.formId == formFilter)
                    filtered.append(row);
            }
            rows = filtered;
        }

        QJsonArray items;
        for (const StagingRow &row : rows) {
            // 列表接口要带出学生姓名（暂存表只存 id/学号，不冗余姓名）
            QString studentName = row.studentName;
            if (studentName.isEmpty() && row.studentId > 0) {
                StudentRow student;
                QString lookupError;
                if (context.repository->studentById(row.studentId, &student, &lookupError))
                    studentName = student.name;
            }
            QJsonObject item;
            item.insert(QStringLiteral("id"), QJsonValue(row.id));
            item.insert(QStringLiteral("person"), row.person);
            item.insert(QStringLiteral("studentNo"), row.studentNo);
            item.insert(QStringLiteral("studentId"), QJsonValue(row.studentId));
            item.insert(QStringLiteral("studentName"), studentName);
            item.insert(QStringLiteral("status"), row.status);
            item.insert(QStringLiteral("note"), row.note);
            item.insert(QStringLiteral("outcome"), row.outcome);
            item.insert(QStringLiteral("message"), row.message);
            item.insert(QStringLiteral("pushedAt"), row.pushedAt);
            item.insert(QStringLiteral("formId"), QJsonValue(row.formId));
            item.insert(QStringLiteral("sessionId"), QJsonValue(row.sessionId));
            item.insert(QStringLiteral("archivedAt"), row.archivedAt);
            items.append(item);
        }

        QJsonObject payload;
        payload.insert(QStringLiteral("items"), items);
        payload.insert(QStringLiteral("count"), items.size());
        payload.insert(QStringLiteral("idleMinutes"), context.staging->idleMinutes());
        payload.insert(QStringLiteral("staleTtlMinutes"), context.staging->staleTtlMinutes());
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/staging/archive"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const qint64 sessionId =
            static_cast<qint64>(body.value(QStringLiteral("sessionId")).toDouble());
        QVector<qint64> ids;
        for (const QJsonValue &value : body.value(QStringLiteral("ids")).toArray())
            ids.append(static_cast<qint64>(value.toDouble()));

        QString archiveError;
        QVector<ArchiveFailure> failures;
        int ignored = 0;
        const int accepted = context.staging->archive(ids, sessionId, caller.describe(),
                                                      request.peerAddress, &archiveError,
                                                      &failures, &ignored);
        // 单条被拒绝属于业务结果：逐条回传原因，记录留在暂存池等老师处理。
        // 只有在一条都没写进去、也没有单条原因时（例如标记归档失败）才整体报错。
        if (!archiveError.isEmpty() && accepted == 0 && failures.isEmpty())
            return badRequest(archiveError);

        const int rejected = static_cast<int>(failures.size());
        recordAudit(context, request, caller, QStringLiteral("staging.archive"),
                    QStringLiteral("归档 %1 条暂存到场次 #%2（忽略重复 %3 条，拒绝 %4 条）")
                        .arg(accepted)
                        .arg(sessionId)
                        .arg(ignored)
                        .arg(rejected));

        QJsonArray failedItems;
        for (const ArchiveFailure &failure : failures) {
            QJsonObject item;
            item.insert(QStringLiteral("id"), QJsonValue(failure.id));
            item.insert(QStringLiteral("studentNo"), failure.studentNo);
            item.insert(QStringLiteral("reason"), failure.reason);
            item.insert(QStringLiteral("message"), failure.message);
            failedItems.append(item);
        }

        QJsonObject payload;
        payload.insert(QStringLiteral("accepted"), accepted);
        payload.insert(QStringLiteral("ignored"), ignored);
        payload.insert(QStringLiteral("rejected"), rejected);
        payload.insert(QStringLiteral("failures"), failedItems);
        payload.insert(QStringLiteral("sessionId"), QJsonValue(sessionId));
        if (!archiveError.isEmpty())
            payload.insert(QStringLiteral("warning"), archiveError);
        return ov::ok(payload);
    });

    // 手工认领：把「查无此人」的暂存记录指到某个学生
    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/staging/:id/resolve"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("记录 id 无效"));

        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;
        const QString studentNo = body.value(QStringLiteral("studentNo")).toString().trimmed();
        if (studentNo.isEmpty())
            return badRequest(QStringLiteral("请提供 studentNo"));

        StudentRow student;
        QString dbError;
        if (!context.repository->studentByNo(studentNo, &student, &dbError))
            return notFoundResponse(QStringLiteral("学号 %1 不在名单里").arg(studentNo));

        if (!context.repository->updateStagingStudent(id, student.studentNo, student.id,
                                                      student.name, &dbError))
            return internalError(dbError);

        recordAudit(context, request, caller, QStringLiteral("staging.resolve"),
                    QStringLiteral("暂存记录 #%1 认领为 %2").arg(id).arg(student.name));

        QJsonObject payload;
        payload.insert(QStringLiteral("id"), QJsonValue(id));
        payload.insert(QStringLiteral("studentNo"), student.studentNo);
        payload.insert(QStringLiteral("studentName"), student.name);
        return ov::ok(payload);
    });

    router.add(QStringLiteral("DELETE"), QStringLiteral("/api/admin/staging/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        QString dbError;
        if (id < 0 || !context.repository->deleteStaging(id, &dbError))
            return internalError(dbError);
        recordAudit(context, request, caller, QStringLiteral("staging.delete"),
                    QStringLiteral("删除暂存记录 #%1").arg(id));
        return jsonOk();
    });

    // 人工审核后流入考勤：由审核员手填「打卡人信息 + 状态」，保证数据正确
    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/staging/:id/admit"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("记录 id 无效"));

        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        StagingRow staged;
        QString dbError;
        if (!context.repository->stagingById(id, &staged, &dbError))
            return notFoundResponse(QStringLiteral("暂存记录不存在"));
        if (!staged.archivedAt.trimmed().isEmpty())
            return HttpResponse::error(409, QStringLiteral("staging_archived"),
                                       QStringLiteral("这条暂存记录已经归档过了"));

        // 审核员填写的打卡人信息（学号或姓名）
        const QString person = body.value(QStringLiteral("person")).toString().trimmed();
        const QString statusWord = body.value(QStringLiteral("status")).toString().trimmed();
        const QString note = body.value(QStringLiteral("note")).toString().trimmed();
        if (person.isEmpty())
            return badRequest(QStringLiteral("请填写签到人信息（学号或姓名）"));
        if (statusWord.isEmpty())
            return badRequest(QStringLiteral("请选择状态"));

        // 解析学生
        QString studentNo = person;
        StudentRow student;
        static const QRegularExpression digits(QStringLiteral("^[0-9]{6,}$"));
        if (!digits.match(person).hasMatch()) {
            QVector<StudentRow> students;
            context.repository->listStudents(QString(), &students, &dbError);
            QString matchedNo;
            int hits = 0;
            for (const StudentRow &row : students) {
                if (row.name.trimmed() == person.simplified()) {
                    ++hits;
                    matchedNo = row.studentNo;
                }
            }
            if (hits == 0)
                return badRequest(QStringLiteral("名单里没有「%1」").arg(person));
            if (hits > 1)
                return badRequest(QStringLiteral("重名，请改填学号"));
            studentNo = matchedNo;
        }
        if (!context.repository->studentByNo(studentNo, &student, &dbError))
            return badRequest(QStringLiteral("学号 %1 不在名单里").arg(studentNo));

        // 场次：优先用请求指定，其次用该表单的定向场次
        qint64 sessionId = static_cast<qint64>(body.value(QStringLiteral("sessionId")).toDouble());
        if (sessionId <= 0 && staged.formId > 0) {
            WpsFormRow form;
            if (context.repository->wpsFormById(staged.formId, &form, &dbError))
                sessionId = form.targetSessionId;
        }
        if (sessionId <= 0)
            return badRequest(QStringLiteral("请先选择要流入的场次"));

        checkin::Request checkinRequest;
        checkinRequest.channel = checkin::Channel::Wps;
        checkinRequest.sessionId = sessionId;
        checkinRequest.studentNo = studentNo;
        checkinRequest.status = statusWord;
        checkinRequest.force = true;
        checkinRequest.idempotencyKey =
            QStringLiteral("wps-admit-%1-%2").arg(sessionId).arg(student.studentNo);
        QJsonObject evidence;
        evidence.insert(QStringLiteral("source"), QStringLiteral("staging-admit"));
        evidence.insert(QStringLiteral("stagedId"), id);
        evidence.insert(QStringLiteral("rawPerson"), staged.person);
        if (!note.isEmpty())
            evidence.insert(QStringLiteral("note"), note);
        checkinRequest.evidence = evidence;

        const checkin::Result result =
            context.checkin->submit(checkinRequest, caller.describe(), request.peerAddress);
        if (result.outcome == checkin::Outcome::Rejected)
            return HttpResponse::error(422, QStringLiteral("checkin_rejected"), result.message);

        QVector<qint64> ids{id};
        context.repository->markStagingArchived(ids, sessionId, &dbError);

        recordAudit(context, request, caller, QStringLiteral("staging.admit"),
                    QStringLiteral("暂存 #%1 流入考勤：%2 %3")
                        .arg(id).arg(student.name, statusWord));

        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("studentNo"), student.studentNo);
        payload.insert(QStringLiteral("studentName"), student.name);
        payload.insert(QStringLiteral("status"), statusWord);
        payload.insert(QStringLiteral("sessionId"), QJsonValue(sessionId));
        payload.insert(QStringLiteral("duplicate"),
                       result.outcome == checkin::Outcome::Duplicate);
        payload.insert(QStringLiteral("message"), result.message);
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/staging/clear"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;
        const qint64 formId = static_cast<qint64>(body.value(QStringLiteral("formId")).toDouble());
        QString dbError;
        const int removed = context.repository->clearStagingPending(formId, &dbError);
        recordAudit(context, request, caller, QStringLiteral("staging.clear"),
                    QStringLiteral("清空暂存 %1 条").arg(removed));
        QJsonObject payload;
        payload.insert(QStringLiteral("removed"), removed);
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/staging/sweep"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QString sweepError;
        const int accepted = context.staging->sweepAuto(&sweepError);
        QJsonObject payload;
        payload.insert(QStringLiteral("archived"), accepted);
        if (!sweepError.isEmpty())
            payload.insert(QStringLiteral("message"), sweepError);
        return ov::ok(payload);
    });

    // ---------------- WPS 表单数据推送（Webhook）----------------
    router.add(QStringLiteral("POST"), QStringLiteral("/api/integrations/wps/webhook"),
               [context](const HttpRequest &request) -> HttpResponse {
        return handleWpsWebhook(context, request);
    });
    // 令牌放路径里：防止 WPS 的输入框把查询串截断
    router.add(QStringLiteral("POST"), QStringLiteral("/api/integrations/wps/webhook/:token"),
               [context](const HttpRequest &request) -> HttpResponse {
        return handleWpsWebhook(context, request);
    });
    // WPS 探活有可能用 GET
    router.add(QStringLiteral("GET"), QStringLiteral("/api/integrations/wps/webhook"),
               [context](const HttpRequest &request) -> HttpResponse {
        return handleWpsWebhook(context, request);
    });
    router.add(QStringLiteral("GET"), QStringLiteral("/api/integrations/wps/webhook/:token"),
               [context](const HttpRequest &request) -> HttpResponse {
        return handleWpsWebhook(context, request);
    });

    // 后台：生成/查看回调令牌
    router.add(QStringLiteral("POST"),
               QStringLiteral("/api/admin/integrations/wps/webhook"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        QJsonObject body;
        if (!request.body.isEmpty() && !parseJsonObject(request, &body, &error))
            return error;

        QString token = context.repository->setting(QStringLiteral("wps.webhookToken"), QString());
        const bool rotate = body.value(QStringLiteral("rotate")).toBool(false);
        QString dbError;
        if (token.isEmpty() || rotate) {
            QByteArray raw(24, 0);
            for (int i = 0; i < raw.size(); ++i)
                raw[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
            token = QString::fromLatin1(raw.toHex());
            if (!context.repository->setSetting(QStringLiteral("wps.webhookToken"), token, &dbError))
                return internalError(dbError);
        }

        // 可选：钉死推送目标场次；不传则按推送日期自动匹配
        if (body.contains(QStringLiteral("sessionId"))) {
            const qint64 pinned =
                static_cast<qint64>(body.value(QStringLiteral("sessionId")).toDouble());
            QString settingError;
            if (!context.repository->setSetting(
                    QStringLiteral("wps.sessionId"),
                    pinned > 0 ? QString::number(pinned) : QString(), &settingError))
                return internalError(settingError);
        }

        QJsonObject payload;
        payload.insert(QStringLiteral("token"), token);
        payload.insert(QStringLiteral("path"), QStringLiteral("/api/integrations/wps/webhook?token=") + token);
        payload.insert(QStringLiteral("sessionId"),
                       context.repository->setting(QStringLiteral("wps.sessionId")));
        return ov::ok(payload);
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
        return ov::ok(payload);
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

        // 逐人签到（WPS 表单回收数据）
        if (kind == QLatin1String("checkins"))
            return importWpsCheckins(context, request, caller, body);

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
            return ov::ok(payload);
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
        return ov::ok(payload);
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
        return ov::ok(payload);
    });

}

} // namespace ov
