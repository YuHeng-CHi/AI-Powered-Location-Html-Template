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
    return jsonOk(payload);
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
    return jsonOk(payload);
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
        return jsonOk(payload);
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
        return jsonOk(payload);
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
        const int accepted = context.staging->archive(ids, sessionId, caller.describe(),
                                                      request.peerAddress, &archiveError);
        if (!archiveError.isEmpty() && accepted == 0)
            return badRequest(archiveError);

        recordAudit(context, request, caller, QStringLiteral("staging.archive"),
                    QStringLiteral("归档 %1 条暂存到场次 #%2").arg(accepted).arg(sessionId));

        QJsonObject payload;
        payload.insert(QStringLiteral("accepted"), accepted);
        payload.insert(QStringLiteral("sessionId"), QJsonValue(sessionId));
        return jsonOk(payload);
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
        return jsonOk(payload);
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
        return jsonOk(payload);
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
        return jsonOk(payload);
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
        return jsonOk(payload);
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
        return jsonOk(payload);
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

}

} // namespace ov
