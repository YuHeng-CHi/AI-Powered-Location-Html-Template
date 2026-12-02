// ============================================================
// http/http_types.cpp
// 职责：HTTP 协议层：连接、报文解析、限流、静态文件、响应渲染
// 约定：本层只做协议与限流，不承载业务规则
// ============================================================
#include "http_types.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>

namespace ov {

QString HttpRequest::header(const QString &name) const
{
    return headers.value(name.toLower());
}

QString HttpRequest::bearerToken() const
{
    const QString auth = header(QStringLiteral("authorization")).trimmed();
    if (auth.size() > 7 && auth.left(7).compare(QLatin1String("bearer "), Qt::CaseInsensitive) == 0)
        return auth.mid(7).trimmed();
    return {};
}

QString HttpRequest::cookie(const QString &name) const
{
    const QString raw = header(QStringLiteral("cookie"));
    if (raw.isEmpty())
        return {};
    const QStringList parts = raw.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const int eq = part.indexOf(QLatin1Char('='));
        if (eq <= 0)
            continue;
        if (part.left(eq).trimmed() == name)
            return part.mid(eq + 1).trimmed();
    }
    return {};
}

QString HttpRequest::queryValue(const QString &name, const QString &defaultValue) const
{
    const auto it = query.constFind(name);
    return it == query.constEnd() ? defaultValue : it.value();
}

QString HttpRequest::pathParam(const QString &name, const QString &defaultValue) const
{
    const auto it = pathParams.constFind(name);
    return it == pathParams.constEnd() ? defaultValue : it.value();
}

qint64 HttpRequest::pathParamInt(const QString &name, qint64 fallback) const
{
    bool ok = false;
    const qint64 value = pathParam(name).toLongLong(&ok);
    return ok ? value : fallback;
}

void HttpResponse::setHeader(const QString &name, const QString &value)
{
    for (auto &pair : headers) {
        if (pair.first.compare(name, Qt::CaseInsensitive) == 0) {
            pair.second = value;
            return;
        }
    }
    headers.append({name, value});
}

void HttpResponse::addHeader(const QString &name, const QString &value)
{
    headers.append({name, value});
}

HttpResponse HttpResponse::json(int status, const QJsonObject &object)
{
    return json(status, QJsonValue(object));
}

HttpResponse HttpResponse::json(int status, const QJsonValue &value)
{
    QJsonDocument document;
    if (value.isArray())
        document = QJsonDocument(value.toArray());
    else if (value.isObject())
        document = QJsonDocument(value.toObject());
    else
        document = QJsonDocument(QJsonArray{value});

    HttpResponse response;
    response.status = status;
    response.setHeader(QStringLiteral("Content-Type"), QStringLiteral("application/json; charset=utf-8"));
    response.setHeader(QStringLiteral("Cache-Control"), QStringLiteral("no-store"));
    response.body = document.toJson(QJsonDocument::Compact);
    return response;
}

HttpResponse HttpResponse::text(int status, const QString &text, const QString &contentType)
{
    HttpResponse response;
    response.status = status;
    response.setHeader(QStringLiteral("Content-Type"), contentType);
    response.setHeader(QStringLiteral("Cache-Control"), QStringLiteral("no-store"));
    response.body = text.toUtf8();
    return response;
}

HttpResponse HttpResponse::error(int status, const QString &code, const QString &message)
{
    QJsonObject object;
    object.insert(QStringLiteral("ok"), false);
    object.insert(QStringLiteral("error"), code);
    object.insert(QStringLiteral("message"), message);
    return json(status, object);
}

HttpResponse HttpResponse::redirect(int status, const QString &location)
{
    HttpResponse response;
    response.status = status;
    response.setHeader(QStringLiteral("Location"), location);
    response.setHeader(QStringLiteral("Cache-Control"), QStringLiteral("no-store"));
    return response;
}

} // namespace ov
