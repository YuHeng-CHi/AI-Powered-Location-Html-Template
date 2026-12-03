// ============================================================
// routes_checkin_helpers.cpp · 签到路由共用工具实现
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
    if (body.value(QStringLiteral("note")).isString())
        request.note = body.value(QStringLiteral("note")).toString();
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



// 下面两个函数在本块之后定义，这里先声明
QString normalizeWpsStatus(const QString &text);
QString resolvePersonToStudentNo(const ApiContext &context, const QString &rawPerson,
                                 QString *errorReason);
HttpResponse importWpsCheckins(const ApiContext &context, const HttpRequest &request,
                               const ApiCaller &caller, const QJsonObject &body);

/// 把任意形状的推送 JSON 摊平成「字段名 → 文本」。
/// WPS 表单推送的 schema 没有公开定版，不同版本/入口可能是
/// {学号: "..."}、{title:"学号", value:"..."}、或者 answers 数组，
/// 这里全都兜住：递归遍历，凡是 key 像字段名、值是标量的都收进来。
void collectWpsFields(const QJsonValue &value, QHash<QString, QString> *out)
{
    if (value.isObject()) {
        const QJsonObject object = value.toObject();

        // 形态 A：{ title|name: "学号", value|answer: "2024..." }
        QString label = object.value(QStringLiteral("title")).toString();
        if (label.isEmpty())
            label = object.value(QStringLiteral("name")).toString();
        if (label.isEmpty())
            label = object.value(QStringLiteral("label")).toString();
        QString answer = object.value(QStringLiteral("value")).toString();
        if (answer.isEmpty()) {
            // 单选/多选的值是数组，例如 ["签到"]
            const QJsonArray values = object.value(QStringLiteral("value")).toArray();
            for (const QJsonValue &item : values) {
                if (item.isString() && !item.toString().trimmed().isEmpty()) {
                    answer = item.toString();
                    break;
                }
            }
        }
        if (answer.isEmpty())
            answer = object.value(QStringLiteral("answer")).toString();
        if (answer.isEmpty())
            answer = object.value(QStringLiteral("content")).toString();
        if (!label.isEmpty() && !answer.isEmpty() && !out->contains(label))
            out->insert(label, answer);

        // 形态 B：{ 学号: "2024..." }
        for (auto it = object.begin(); it != object.end(); ++it) {
            const QJsonValue child = it.value();
            if (child.isString() || child.isDouble() || child.isBool()) {
                if (!out->contains(it.key()))
                    out->insert(it.key(), child.toVariant().toString());
            } else {
                collectWpsFields(child, out);
            }
        }
    } else if (value.isArray()) {
        for (const QJsonValue &child : value.toArray())
            collectWpsFields(child, out);
    }
}

/// 按别名模糊取字段（key 包含别名即可，兼容「学号（必填）」这类后缀）。
QString pickWpsField(const QHash<QString, QString> &fields, const QStringList &aliases)
{
    for (const QString &alias : aliases) {
        for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
            if (it.key().trimmed().compare(alias, Qt::CaseInsensitive) == 0)
                return it.value().trimmed();
        }
    }
    for (const QString &alias : aliases) {
        for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
            if (it.key().contains(alias, Qt::CaseInsensitive))
                return it.value().trimmed();
        }
    }
    return {};
}

/// WPS 绑定校验时会带 bind_code，要求接收方原样回传。
QString findBindCode(const QJsonValue &value)
{
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (it.key().compare(QStringLiteral("bind_code"), Qt::CaseInsensitive) == 0
                || it.key().compare(QStringLiteral("bindCode"), Qt::CaseInsensitive) == 0) {
                const QJsonValue child = it.value();
                if (child.isString())
                    return child.toString();
                if (child.isDouble())
                    return QString::number(child.toVariant().toLongLong());
            }
        }
        for (auto it = object.begin(); it != object.end(); ++it) {
            const QString nested = findBindCode(it.value());
            if (!nested.isEmpty())
                return nested;
        }
    } else if (value.isArray()) {
        for (const QJsonValue &child : value.toArray()) {
            const QString nested = findBindCode(child);
            if (!nested.isEmpty())
                return nested;
        }
    }
    return {};
}

/// WPS 表单数据推送接收端。
/// 鉴权用共享令牌（?token= 或 X-Webhook-Token 头），因为 WPS 的签名算法未公开。
HttpResponse handleWpsWebhook(const ApiContext &context, const HttpRequest &request)
{
    // 留痕：WPS 那边配置失败时，可以从运行日志里看到它到底发了什么
    qInfo().noquote() << QStringLiteral("📥 WPS 推送: %1 %2 ct=%3 body=%4")
                             .arg(request.method, request.path,
                                  request.header(QStringLiteral("content-type")))
                             .arg(QString::fromUtf8(request.body).left(1500));

    // ---- 绑定校验（放在最前面，且不依赖 JSON 解析）----
    // WPS 探活/绑定时可能用 GET 带 ?bind_code=，也可能用 POST 发 JSON；
    // 正文也可能是 application/json 之外的格式，所以这里三重兜底。
    {
        const QString rawBody = QString::fromUtf8(request.body);
        // 真实答卷推送（create_answer / update_answer）里可能带着和绑定码同值的字段，
        // 绝不能被当成 bind 请求吞掉——只认显式 bind 事件或查询串。
        const bool answerPush = rawBody.contains(QStringLiteral("\"create_answer\""))
            || rawBody.contains(QStringLiteral("\"update_answer\""));
        QString bindCode = request.queryValue(QStringLiteral("bind_code")).trimmed();
        if (answerPush)
            bindCode.clear();
        if (bindCode.isEmpty() && !answerPush) {
            const QString raw = rawBody;
            const QRegularExpression jsonRe(
                QStringLiteral("\"bind_?[Cc]ode\"\\s*:\\s*\"([^\"]+)\""));
            const QRegularExpression formRe(QStringLiteral("bind_?code=([^&\\s]+)"));
            auto match = jsonRe.match(raw);
            if (!match.hasMatch())
                match = formRe.match(raw);
            if (match.hasMatch())
                bindCode = match.captured(1).trimmed();
        }
        if (!bindCode.isEmpty()) {
            qInfo().noquote() << "wps webhook: 绑定校验 bind_code=" + bindCode;
            return jsonOk({{QStringLiteral("bind_code"), bindCode}});
        }
    }

    // GET 到这里还没拿到 bind_code：当作探活，直接 200
    if (request.method.compare(QStringLiteral("GET"), Qt::CaseInsensitive) == 0) {
        return jsonOk({{QStringLiteral("service"), QStringLiteral("wps-webhook")},
                       {QStringLiteral("ok"), true}});
    }

    QJsonObject body;
    HttpResponse parseError;
    if (!parseJsonObject(request, &body, &parseError))
        return parseError;

    // 多表单：令牌 -> 表单行（令牌可能带在路径、查询串或请求头里）
    QString providedToken = request.queryValue(QStringLiteral("token"),
                                               request.header(QStringLiteral("x-webhook-token")));
    if (providedToken.isEmpty())
        providedToken = request.pathParam(QStringLiteral("token"));
    // B 方案：地址形如 .../webhook?bind_code=<令牌>，令牌放在 bind_code 查询串里
    if (providedToken.isEmpty())
        providedToken = request.queryValue(QStringLiteral("bind_code")).trimmed();
    WpsFormRow boundForm;
    QString formError;
    bool hasForm = context.repository->wpsFormByToken(providedToken, &boundForm, &formError);
    if (!hasForm) {
        // 令牌必须匹配：要么是某张表单的令牌，要么是升级前的全局令牌
        const QString legacy = context.repository->setting(QStringLiteral("wps.webhookToken"));
        const bool legacyOk = !legacy.isEmpty() && providedToken == legacy;
        if (!legacyOk) {
            return HttpResponse::error(401, QStringLiteral("invalid_token"),
                                       QStringLiteral("回调令牌不匹配"));
        }
        // 旧全局令牌：系统只有一张表单时归给它，避免产生孤儿数据
        QVector<WpsFormRow> allForms;
        if (context.repository->listWpsForms(&allForms, &formError) && allForms.size() == 1) {
            boundForm = allForms.first();
            hasForm = true;
            qInfo().noquote() << QStringLiteral("wps webhook: 旧全局令牌，归到唯一表单 #%1")
                                     .arg(boundForm.id);
        }
    }

    // ---- 绑定校验 ----
    QString bindCode = findBindCode(body);

    // WPS 实际发来的是 {"event":"bind", ...}，body 里没有 bind_code；
    // 它要求接收方返回弹窗上显示的那串数字，所以从 ?bind_code= 或设置里取。
    const QString eventName = body.value(QStringLiteral("event")).toString();
    const bool isBindEvent =
        eventName.compare(QStringLiteral("bind"), Qt::CaseInsensitive) == 0;
    if (isBindEvent && bindCode.isEmpty())
        bindCode = request.queryValue(QStringLiteral("bind_code")).trimmed();
    if (isBindEvent && bindCode.isEmpty())
        bindCode = context.repository->setting(QStringLiteral("wps.bindCode"));

    if (!bindCode.isEmpty()) {
        qInfo().noquote() << "wps webhook: 绑定校验回显 bind_code=" + bindCode;
        {
            QString bindError;
            const QString stamp = QDateTime::currentDateTime().toString(Qt::ISODate);
            context.repository->setSetting(QStringLiteral("wps.lastBindAt"), stamp, &bindError);
            if (hasForm)
                context.repository->touchWpsForm(boundForm.id, QString(), stamp, &bindError);
        }
        // 只回这一个字段，避免平台做严格比对
        HttpResponse bindResponse;
        bindResponse.status = 200;
        bindResponse.setHeader(QStringLiteral("Content-Type"),
                               QStringLiteral("application/json; charset=utf-8"));
        bindResponse.body =
            QJsonDocument(QJsonObject{{QStringLiteral("bind_code"), bindCode}})
                .toJson(QJsonDocument::Compact);
        return bindResponse;
    }
    if (isBindEvent) {
        qWarning().noquote() << "wps webhook: 收到 bind 事件但没有绑定码";
        return HttpResponse::error(
            400, QStringLiteral("missing_bind_code"),
            QStringLiteral("请在回调地址后加 ?bind_code=WPS 弹窗里显示的那串数字"));
    }


    // ---- 正式推送 ----
    const QString token =
        context.repository->setting(QStringLiteral("wps.webhookToken"), QString());
    if (token.isEmpty()) {
        return HttpResponse::error(
            501, QStringLiteral("not_implemented"),
            QStringLiteral("尚未启用 WPS 数据推送；请在后台「WPS 表单签到」页生成回调地址"));
    }

    // 令牌可以放在查询串、请求头，或者路径里
    QString provided = request.queryValue(QStringLiteral("token"),
                                          request.header(QStringLiteral("x-webhook-token")));
    if (provided.isEmpty())
        provided = request.pathParam(QStringLiteral("token"));

    if (!hasForm && provided != token) {
        return HttpResponse::error(401, QStringLiteral("invalid_token"),
                                   QStringLiteral("回调令牌不匹配"));
    }

    QHash<QString, QString> fields;
    collectWpsFields(body, &fields);

    // 新表单只有一个「打卡人信息」字段：学号或姓名都行；解析失败也先落暂存，
    // 老师能在看板上看到「查无此人」的记录再手动处理。
    QString person = pickWpsField(fields, {QStringLiteral("打卡信息"),
                                           QStringLiteral("打卡人信息"),
                                           QStringLiteral("签到人"),
                                           QStringLiteral("打卡人"),
                                           QStringLiteral("姓名")});
    // 兼容旧表单：没有「打卡人信息」时退回学号字段
    if (person.isEmpty())
        person = pickWpsField(fields, {QStringLiteral("学号"), QStringLiteral("studentNo")});

    // 探活请求（没有任何答案字段）：返回 200，让 WPS 认为地址可达
    if (fields.isEmpty()) {
        return jsonOk({{QStringLiteral("service"), QStringLiteral("wps-webhook")},
                       {QStringLiteral("ok"), true}});
    }
    if (person.isEmpty()) {
        // 表单字段名可能是自定义的（如「打卡签到but奶龙版」），
        // 此时拿第一个不像状态的值当打卡人，仍然落暂存让老师认领——
        // 绝不能因为认不出字段就拒收，数据丢了没法补。
        static const QStringList statusWords = {
            QStringLiteral("已到"), QStringLiteral("迟到"), QStringLiteral("早退"),
            QStringLiteral("请假"), QStringLiteral("缺勤"), QStringLiteral("正常"),
            QStringLiteral("出席"), QStringLiteral("未到")};
        // 技术字段（qid/type/title/rid…）绝不能被当成打卡人
        static const QStringList technicalKeys = {
            QStringLiteral("qid"), QStringLiteral("type"), QStringLiteral("title"),
            QStringLiteral("event"), QStringLiteral("version"), QStringLiteral("rid"),
            QStringLiteral("formid"), QStringLiteral("creatorid"), QStringLiteral("creatorname"),
            QStringLiteral("aid"), QStringLiteral("label"), QStringLiteral("name"),
            QStringLiteral("value"), QStringLiteral("answer"), QStringLiteral("content"),
            QStringLiteral("text"), QStringLiteral("eventts"), QStringLiteral("messagets"),
            QStringLiteral("ts")};
        const auto usable = [&](const QString &key, const QString &value) {
            if (value.trimmed().isEmpty() || statusWords.contains(value.trimmed()))
                return false;
            // 13 位毫秒时间戳（eventTs/messageTs）绝不能被当成打卡人
            const QString trimmedValue = value.trimmed();
            if (trimmedValue.size() >= 11
                && std::all_of(trimmedValue.begin(), trimmedValue.end(),
                               [](QChar ch) { return ch.isDigit(); }))
                return false;
            if (technicalKeys.contains(key.toLower()))
                return false;
            if (key.contains(QStringLiteral("状态")) || key.contains(QStringLiteral("考勤")))
                return false;
            return true;
        };
        // 第一轮：优先挑能解析成学生的值（纯数字学号或名单里的姓名）
        for (auto it = fields.constBegin(); it != fields.constEnd() && person.isEmpty(); ++it) {
            if (!usable(it.key(), it.value()))
                continue;
            QString reason;
            if (!resolvePersonToStudentNo(context, it.value(), &reason).isEmpty())
                person = it.value().trimmed();
        }
        // 第二轮：实在认不出，取第一个看起来像人名的值，留待人工认领
        if (person.isEmpty()) {
            for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
                if (!usable(it.key(), it.value()))
                    continue;
                person = it.value().trimmed();
                break;
            }
        }
        if (!person.isEmpty())
            qInfo().noquote() << "wps webhook: 字段名未识别，暂用该值作为打卡人：" << person;
    }
    if (person.isEmpty()) {
        qWarning().noquote() << "wps webhook: 推送里找不到任何可用字段，原始报文："
                             << QString::fromUtf8(
                                    QJsonDocument(body).toJson(QJsonDocument::Compact))
                                    .left(500);
        return badRequest(QStringLiteral("推送数据为空"));
    }

    const QString statusText = pickWpsField(fields, {QStringLiteral("你的状态"),
                                                     QStringLiteral("本次考勤"),
                                                     QStringLiteral("今日状态"),
                                                     QStringLiteral("签到状态"),
                                                     QStringLiteral("状态"),
                                                     QStringLiteral("status")});
    // WPS 的「其他__」式选项，值形如「备注: 去看演唱会」——
    // 冒号前面是选项名（状态），后面是用户填的文字（备注）
    QString statusWord = statusText;
    QString noteFromStatus;
    for (const QChar sep : {QChar(':'), QChar(0xFF1A)}) {
        const int idx = statusText.indexOf(sep);
        if (idx > 0) {
            statusWord = statusText.left(idx).trimmed();
            noteFromStatus = statusText.mid(idx + 1).trimmed();
            break;
        }
    }
    QString note = pickWpsField(fields, {QStringLiteral("备注"),
                                         QStringLiteral("请假事由"),
                                         QStringLiteral("请假原因")});
    if (note.isEmpty())
        note = noteFromStatus;

    // ---- 落暂存池：不直接写考勤 ----
    // 一张表单可以连续签到多节课：推送先进暂存，老师（或空闲 30 分钟后）
    // 统一归档到场次，避免每节课都重新绑定 WPS。
    if (!context.staging)
        return internalError(QStringLiteral("暂存服务未装配"));

    StagingRow staged;
    QString stageError;
    // aid = WPS 答卷 id：同一条答卷被修改时用它定位并原地更新
    const QString answerId = body.value(QStringLiteral("aid")).toString().trimmed();
    if (!context.staging->stage(answerId, person, normalizeWpsStatus(statusWord), note,
                                QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact)),
                                &staged, &stageError)) {
        return badRequest(stageError);
    }

    bool archivedNow = false;
    int archivedCount = 0;
    if (hasForm) {
        QString touchError;
        if (staged.id > 0)
            context.repository->updateStagingFormId(staged.id, boundForm.id, &touchError);
        context.repository->touchWpsForm(boundForm.id,
                                         QDateTime::currentDateTime().toString(Qt::ISODate),
                                         QString(), &touchError);

        // 表单已定向到场次：实时入库，学生打卡后立刻能在考勤里看到；
        // 没定向（Free）才留在暂存池等人工归档。
        if (boundForm.targetSessionId > 0 && staged.id > 0
            && !staged.studentNo.trimmed().isEmpty()) {
            QVector<qint64> ids{staged.id};
            QString archiveError;
            archivedCount = context.staging->archive(ids, boundForm.targetSessionId,
                                                     QStringLiteral("wps-webhook"),
                                                     request.peerAddress, &archiveError);
            archivedNow = archivedCount > 0;
            if (!archivedNow && !archiveError.isEmpty())
                qWarning().noquote() << "wps webhook: 实时入库失败：" << archiveError;
        }
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("formRowId"), QJsonValue(hasForm ? boundForm.id : 0));
    payload.insert(QStringLiteral("archived"), archivedNow);
    payload.insert(QStringLiteral("staged"), staged.outcome != QLatin1String("updated"));
    payload.insert(QStringLiteral("updated"), staged.outcome == QLatin1String("updated"));
    payload.insert(QStringLiteral("aid"), staged.aid);
    payload.insert(QStringLiteral("stagedId"), QJsonValue(staged.id));
    payload.insert(QStringLiteral("person"), staged.person);
    payload.insert(QStringLiteral("studentNo"), staged.studentNo);
    payload.insert(QStringLiteral("studentName"), staged.studentName);
    payload.insert(QStringLiteral("status"), staged.status);
    payload.insert(QStringLiteral("outcome"), staged.outcome);
    payload.insert(QStringLiteral("message"), staged.message);
    return ov::ok(payload);
}


/// 把「打卡人信息」解析成学号。
/// 表单只留一个字段，学生填学号或姓名都行：
///   - 纯数字（>=6 位）→ 当学号
///   - 其它 → 按姓名在名单里精确匹配
/// 返回空字符串表示解析失败，原因写进 errorReason。
QString resolvePersonToStudentNo(const ApiContext &context, const QString &rawPerson,
                                 QString *errorReason)
{
    const QString person = rawPerson.trimmed();
    if (person.isEmpty())
        return {};

    static const QRegularExpression digits(QStringLiteral("^[0-9]{6,}$"));
    if (digits.match(person).hasMatch())
        return person;

    QVector<StudentRow> students;
    QString dbError;
    if (!context.repository->listStudents(QString(), &students, &dbError)) {
        if (errorReason)
            *errorReason = QStringLiteral("读取名单失败");
        return {};
    }

    const QString target = person.simplified();
    QString matched;
    for (const StudentRow &student : students) {
        if (student.name.trimmed() != target)
            continue;
        if (!matched.isEmpty()) {
            if (errorReason)
                *errorReason = QStringLiteral("名单里有重名「%1」，请改填学号").arg(target);
            return {};
        }
        matched = student.studentNo;
    }
    if (matched.isEmpty() && errorReason)
        *errorReason = QStringLiteral("名单里没有「%1」").arg(target);
    return matched;
}

/// WPS 表单里的状态词 → 系统状态码。
QString normalizeWpsStatus(const QString &text)
{
    const QString value = text.trimmed();
    // 已经是状态码就直接放过：调用链里会出现「归一化 -> 再归一化」，
    // 第二次遇到 leave/late 这类英文码时不该再走中文关键词匹配。
    if (value.contains(QStringLiteral("签到")) && !value.contains(QStringLiteral("未签到")))
        return value.contains(QStringLiteral("迟到")) ? QStringLiteral("late") : QStringLiteral("present");
    static const QStringList knownCodes = {
        QStringLiteral("present"), QStringLiteral("late"), QStringLiteral("early"),
        QStringLiteral("absent"),  QStringLiteral("leave")};
    if (knownCodes.contains(value.toLower()))
        return value.toLower();
    if (value.contains(QStringLiteral("备注")) || value.contains(QStringLiteral("特殊")))
        return QStringLiteral("special");
    if (value.contains(QStringLiteral("请假")) || value.contains(QStringLiteral("病假"))
        || value.contains(QStringLiteral("事假")))
        return QStringLiteral("leave");
    if (value.contains(QStringLiteral("迟到")))
        return QStringLiteral("late");
    if (value.contains(QStringLiteral("早退")))
        return QStringLiteral("early");
    if (value.contains(QStringLiteral("缺勤")) || value.contains(QStringLiteral("未到"))
        || value.contains(QStringLiteral("旷课")))
        return QStringLiteral("absent");
    return QStringLiteral("present");
}

/// WPS 表单回收的逐人签到数据 → 落库。
/// 每行都过一遍 CheckinService，因此和手动/扫码签到共用同一套
/// 时间窗、地理围栏、幂等去重与事件留痕。
HttpResponse importWpsCheckins(const ApiContext &context, const HttpRequest &request,
                               const ApiCaller &caller, const QJsonObject &body)
{
    SessionRow session;
    QString dbError;
    qint64 sessionId = static_cast<qint64>(body.value(QStringLiteral("sessionId")).toDouble());
    if (sessionId > 0) {
        if (!context.repository->sessionById(sessionId, &session, &dbError))
            return badRequest(QStringLiteral("场次不存在"));
    } else {
        const QString date = body.value(QStringLiteral("date")).toString().trimmed();
        if (date.isEmpty())
            return badRequest(QStringLiteral("请指定 sessionId 或 date"));
        if (!context.repository->sessionByDate(date, &session, &dbError))
            return badRequest(QStringLiteral("该日期没有场次：") + date);
        sessionId = session.id;
    }

    // 补录历史场次会撞上「签到时间窗」：给一个显式开关，而不是悄悄绕过
    const bool force = body.value(QStringLiteral("force")).toBool(false);
    if (force && !caller.isAdmin() && !caller.hasScope(QStringLiteral("checkin:force")))
        return HttpResponse::error(403, QStringLiteral("scope_denied"),
                                   QStringLiteral("缺少强制补录权限"));

    const QVector<QStringList> fields = {
        headerAliases({"studentNo", "学号"}),
        headerAliases({"name", "姓名"}),
        headerAliases({"status", "本次考勤", "签到状态", "状态", "考勤状态"}),
        headerAliases({"submittedAt", "提交时间", "签到时间"}),
        headerAliases({"note", "备注", "请假事由"}),
        headerAliases({"person", "打卡人信息", "签 到 人", "签到人"}),
    };

    QJsonArray rows;
    HttpResponse error;
    if (!extractRows(body, fields, &rows, &error))
        return error;
    if (rows.isEmpty())
        return badRequest(QStringLiteral("没有可导入的数据行"));

    int accepted = 0;
    int duplicates = 0;
    int rejected = 0;
    QJsonArray details;

    // extractRows 返回的是「按别名命名的对象数组」，不是二维数组
    for (const QJsonValue &value : rows) {
        const QJsonObject row = value.toObject();
        QString studentNo = row.value(QStringLiteral("studentNo")).toString().trimmed();
        const QString name = row.value(QStringLiteral("name")).toString().trimmed();
        const QString person = row.value(QStringLiteral("person")).toString().trimmed();
        QString personError;
        if (!person.isEmpty())
            studentNo = resolvePersonToStudentNo(context, person, &personError);
        const QString status = normalizeWpsStatus(row.value(QStringLiteral("status")).toString());
        const QString submittedAt = row.value(QStringLiteral("submittedAt")).toString().trimmed();
        const QString note = row.value(QStringLiteral("note")).toString().trimmed();

        QJsonObject detail;
        detail.insert(QStringLiteral("studentNo"), studentNo);
        detail.insert(QStringLiteral("name"), name);
        detail.insert(QStringLiteral("status"), status);

        if (studentNo.isEmpty()) {
            rejected++;
            detail.insert(QStringLiteral("outcome"), QStringLiteral("rejected"));
            detail.insert(QStringLiteral("message"),
                          personError.isEmpty() ? QStringLiteral("缺少打卡人信息")
                                                : personError);
            details.append(detail);
            continue;
        }

        checkin::Request checkinRequest;
        checkinRequest.channel = checkin::Channel::Wps;
        checkinRequest.sessionId = sessionId;
        checkinRequest.studentNo = studentNo;
        checkinRequest.status = status;
        checkinRequest.note = note;
        checkinRequest.force = force;
        // 同一场次同一学生只记一次：脚本/页面重复导入是安全的
        checkinRequest.idempotencyKey =
            QStringLiteral("wps-%1-%2").arg(session.date, studentNo);

        QJsonObject evidence;
        evidence.insert(QStringLiteral("source"), QStringLiteral("wps-form"));
        if (!submittedAt.isEmpty())
            evidence.insert(QStringLiteral("submittedAt"), submittedAt);
        if (!note.isEmpty())
            evidence.insert(QStringLiteral("note"), note);
        checkinRequest.evidence = evidence;

        const checkin::Result result = context.checkin->submit(
            checkinRequest, caller.describe(), request.peerAddress);

        if (result.outcome == checkin::Outcome::Duplicate) {
            duplicates++;
            detail.insert(QStringLiteral("outcome"), QStringLiteral("duplicate"));
            detail.insert(QStringLiteral("message"), QStringLiteral("这条签到已经处理过了"));
        } else if (result.outcome == checkin::Outcome::Rejected) {
            rejected++;
            detail.insert(QStringLiteral("outcome"), QStringLiteral("rejected"));
            detail.insert(QStringLiteral("message"), result.message);
            detail.insert(QStringLiteral("reason"), result.reason);
        } else {
            accepted++;
            detail.insert(QStringLiteral("outcome"), QStringLiteral("accepted"));
            detail.insert(QStringLiteral("message"), QStringLiteral("已记录"));
        }
        details.append(detail);
    }

    recordAudit(context, request, caller, QStringLiteral("wps.checkin_import"),
                QStringLiteral("WPS 表单签到导入：成功 %1 / 重复 %2 / 拒绝 %3（场次 %4）")
                    .arg(accepted).arg(duplicates).arg(rejected).arg(sessionId));

    QJsonObject payload;
    payload.insert(QStringLiteral("kind"), QStringLiteral("checkins"));
    payload.insert(QStringLiteral("sessionId"), QJsonValue(sessionId));
    payload.insert(QStringLiteral("date"), session.date);
    payload.insert(QStringLiteral("course"), session.course);
    payload.insert(QStringLiteral("total"), rows.size());
    payload.insert(QStringLiteral("accepted"), accepted);
    payload.insert(QStringLiteral("duplicates"), duplicates);
    payload.insert(QStringLiteral("rejected"), rejected);
    payload.insert(QStringLiteral("force"), force);
    payload.insert(QStringLiteral("details"), details);
    return ov::ok(payload);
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


} // namespace ov
