// ============================================================
// http/router.h
// 职责：HTTP 协议层：连接、报文解析、限流、静态文件、响应渲染
// 约定：本层只做协议与限流，不承载业务规则
// ============================================================
#pragma once

#include "http_types.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <functional>

namespace ov {

/// 极简路由表：精确匹配为主，并支持 :name 形式的单段参数（如 /api/admin/students/:id）。
/// 命中的参数写入 HttpRequest::pathParams，handler 通过 request.pathParam("id") 读取。
class Router {
public:
    using Handler = std::function<HttpResponse(const HttpRequest &)>;

    void add(const QString &method, const QString &path, Handler handler);
    /// dispatch 返回 true 表示命中并已填充 response；未命中返回 false，由调用方回退到静态文件或 404。
    /// request 为非 const：命中时会把路径参数写回 request.pathParams。
    bool dispatch(HttpRequest &request, HttpResponse *response) const;
    /// 路径是否有任何已注册的方法（用于区分 404 / 405）。
    bool hasPath(const QString &path) const;
    int routeCount() const;

    /// 把 /a/b/5 与 /a/b/:id 匹配，成功时输出 {id: "5"}。
    static bool matchPath(const QStringList &patternSegments, const QStringList &pathSegments,
                          QHash<QString, QString> *params);
    static QStringList splitPath(const QString &path);

private:
    struct Entry {
        QString method;
        QString path;
        QStringList segments;
        Handler handler;
    };
    QList<Entry> m_routes;
};

} // namespace ov
