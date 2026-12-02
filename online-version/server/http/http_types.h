// ============================================================
// http/http_types.h
// 职责：HTTP 协议层：连接、报文解析、限流、静态文件、响应渲染
// 约定：本层只做协议与限流，不承载业务规则
// ============================================================
#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QPair>
#include <QString>

namespace ov {

/// 已解析的 HTTP 请求。由 HttpServer 构造，交给 Router / 静态文件服务 / API handler 使用。
struct HttpRequest {
    QString method;                  ///< 大写方法名，如 "GET"
    QString path;                    ///< 已 URL 解码的路径，如 "/api/auth/login"
    QHash<QString, QString> query;   ///< 已 URL 解码的查询参数
    QHash<QString, QString> pathParams; ///< 路由参数（/:id 等），由 Router 命中时填充
    QHash<QString, QString> headers; ///< 头名统一为小写
    QByteArray body;                 ///< 原始请求体
    QString peerAddress;             ///< 客户端 IP（日志用）

    /// 头查找（name 大小写不敏感）。
    QString header(const QString &name) const;
    /// 解析 "Authorization: Bearer xxx"，无则返回空串。
    QString bearerToken() const;
    /// 解析 Cookie 中指定键的值，无则返回空串。
    QString cookie(const QString &name) const;
    /// 查询参数（已解码），无则返回 defaultValue。
    QString queryValue(const QString &name, const QString &defaultValue = QString()) const;
    /// 路由路径参数，无则返回 defaultValue。
    QString pathParam(const QString &name, const QString &defaultValue = QString()) const;
    /// 路由路径参数转整数，非法返回 fallback。
    qint64 pathParamInt(const QString &name, qint64 fallback = 0) const;
};

/// HTTP 响应。
struct HttpResponse {
    int status = 200;
    QList<QPair<QString, QString>> headers;
    QByteArray body;

    /// 设置头（同名则覆盖，名称大小写不敏感）。
    void setHeader(const QString &name, const QString &value);
    /// 追加头（如多条 Set-Cookie）。
    void addHeader(const QString &name, const QString &value);

    static HttpResponse json(int status, const QJsonObject &object);
    static HttpResponse json(int status, const QJsonValue &value);
    static HttpResponse text(int status, const QString &text,
                             const QString &contentType = QStringLiteral("text/plain; charset=utf-8"));
    /// 统一错误体：{"ok":false,"error":code,"message":message}
    static HttpResponse error(int status, const QString &code, const QString &message);
    static HttpResponse redirect(int status, const QString &location);
};

} // namespace ov
