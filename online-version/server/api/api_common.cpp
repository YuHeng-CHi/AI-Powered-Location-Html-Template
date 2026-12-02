// ============================================================
// api/api_common.cpp
// 职责：API 公共工具：响应构造（含协议 v2 包络）、参数解析、行数据提取
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#include "api_common.h"

#include "csv.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QString>
#include <QUrl>

namespace ov {

HttpResponse jsonOk(const QJsonObject &extra)
{
    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    for (auto it = extra.constBegin(); it != extra.constEnd(); ++it)
        payload.insert(it.key(), it.value());
    return HttpResponse::json(200, payload);
}

HttpResponse ok(const QJsonObject &data)
{
    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("data"), data);
    payload.insert(QStringLiteral("error"), QJsonValue::Null);
    return HttpResponse::json(200, payload);
}

HttpResponse okDual(const QJsonObject &payload)
{
    QJsonObject merged = payload;
    merged.insert(QStringLiteral("data"), payload);
    return jsonOk(merged);
}

HttpResponse fail(int status, const QString &code, const QString &message)
{
    QJsonObject error;
    error.insert(QStringLiteral("code"), code);
    error.insert(QStringLiteral("message"), message);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), false);
    payload.insert(QStringLiteral("data"), QJsonValue::Null);
    payload.insert(QStringLiteral("error"), error);
    return HttpResponse::json(status, payload);
}

HttpResponse badRequest(const QString &message)
{
    return HttpResponse::error(400, QStringLiteral("bad_request"), message);
}

HttpResponse unauthorizedResponse()
{
    return HttpResponse::error(401, QStringLiteral("unauthorized"),
                               QStringLiteral("登录已失效，请重新登录"));
}

HttpResponse forbiddenResponse()
{
    return HttpResponse::error(403, QStringLiteral("forbidden"),
                               QStringLiteral("当前账号没有该操作权限"));
}

HttpResponse notFoundResponse(const QString &message)
{
    return HttpResponse::error(404, QStringLiteral("not_found"),
                               message.isEmpty() ? QStringLiteral("请求的资源不存在") : message);
}

HttpResponse conflictResponse(const QString &message)
{
    return HttpResponse::error(409, QStringLiteral("conflict"), message);
}

HttpResponse internalError(const QString &detail)
{
    if (!detail.isEmpty())
        qWarning().noquote() << "api:" << detail;
    return HttpResponse::error(500, QStringLiteral("internal_error"),
                               QStringLiteral("服务器内部错误，请稍后再试"));
}

bool parseJsonObject(const HttpRequest &request, QJsonObject *out, HttpResponse *errorResponse)
{
    if (request.body.isEmpty()) {
        if (errorResponse)
            *errorResponse = badRequest(QStringLiteral("请求体不能为空"));
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (errorResponse)
            *errorResponse = badRequest(QStringLiteral("请求体必须是合法的 JSON 对象"));
        return false;
    }
    if (out)
        *out = document.object();
    return true;
}

int parseLimitParam(const HttpRequest &request, int def, int max)
{
    const QString raw = request.queryValue(QStringLiteral("limit"));
    if (raw.isEmpty())
        return def;
    bool ok = false;
    const int value = raw.toInt(&ok);
    if (!ok || value <= 0)
        return -1;
    return qMin(value, max);
}

int parseOffsetParam(const HttpRequest &request)
{
    bool ok = false;
    const int value = request.queryValue(QStringLiteral("offset")).toInt(&ok);
    return (ok && value > 0) ? value : 0;
}

qint64 parseIdParam(const HttpRequest &request, const QString &name)
{
    bool ok = false;
    const qint64 value = request.pathParam(name).toLongLong(&ok);
    return (ok && value > 0) ? value : -1;
}

HttpResponse attachmentResponse(const QByteArray &content, const QString &contentType,
                                const QString &utf8FileName, const QString &asciiFileName)
{
    HttpResponse response;
    response.status = 200;
    response.setHeader(QStringLiteral("Content-Type"), contentType);
    response.setHeader(QStringLiteral("Cache-Control"), QStringLiteral("no-store"));
    response.setHeader(QStringLiteral("Content-Disposition"),
                       QStringLiteral("attachment; filename=\"%1\"; filename*=UTF-8''%2")
                           .arg(asciiFileName, QString::fromLatin1(
                                                    QUrl::toPercentEncoding(utf8FileName))));
    response.body = content;
    return response;
}

bool extractRows(const QJsonObject &body, const QVector<QStringList> &fieldAliases,
                 QJsonArray *out, HttpResponse *errorResponse)
{
    if (body.value(QStringLiteral("rows")).isArray()) {
        *out = body.value(QStringLiteral("rows")).toArray();
        return true;
    }

    const QJsonValue csvValue = body.value(QStringLiteral("csv"));
    if (!csvValue.isString() || csvValue.toString().trimmed().isEmpty()) {
        if (errorResponse)
            *errorResponse = badRequest(QStringLiteral("缺少 rows 数组或 csv 文本"));
        return false;
    }

    QVector<QStringList> records;
    QString parseError;
    if (!parseCsv(csvValue.toString(), &records, &parseError)) {
        if (errorResponse)
            *errorResponse = badRequest(QStringLiteral("CSV 解析失败：") + parseError);
        return false;
    }
    if (records.size() < 2) {
        if (errorResponse)
            *errorResponse = badRequest(QStringLiteral("CSV 至少需要一行表头和一行数据"));
        return false;
    }

    const CsvHeaderMap map(records.first());
    QVector<int> indexes;
    indexes.reserve(fieldAliases.size());
    for (const QStringList &names : fieldAliases)
        indexes.append(names.isEmpty() ? -1 : map.indexOfAny(names));

    QJsonArray rows;
    for (qsizetype i = 1; i < records.size(); ++i) {
        const QStringList &record = records.at(i);
        QJsonObject object;
        for (qsizetype f = 0; f < fieldAliases.size(); ++f) {
            if (indexes.at(f) < 0 || fieldAliases.at(f).isEmpty())
                continue;
            object.insert(fieldAliases.at(f).first(), record.value(indexes.at(f)).trimmed());
        }
        if (!object.isEmpty())
            rows.append(object);
    }
    if (rows.isEmpty()) {
        if (errorResponse)
            *errorResponse = badRequest(QStringLiteral("CSV 没有有效数据行"));
        return false;
    }
    *out = rows;
    return true;
}

QStringList headerAliases(std::initializer_list<const char *> names)
{
    QStringList list;
    list.reserve(static_cast<int>(names.size()));
    for (const char *name : names)
        list.append(QString::fromUtf8(name));
    return list;
}

QString sessionCookie(const QString &token, int maxAgeSeconds)
{
    // HttpOnly：JS 取不到，XSS 也偷不走；SameSite=Lax：常规跳转仍会带上
    QString value = QStringLiteral("%1=%2; Path=/; HttpOnly; SameSite=Lax")
                        .arg(QString::fromLatin1(kSessionCookie), token);
    if (maxAgeSeconds > 0)
        value += QStringLiteral("; Max-Age=%1").arg(maxAgeSeconds);
    return value;
}

QString clearedSessionCookie()
{
    return QStringLiteral("%1=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0")
        .arg(QString::fromLatin1(kSessionCookie));
}

} // namespace ov
