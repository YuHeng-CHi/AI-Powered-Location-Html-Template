#pragma once

#include "http_types.h"

#include <QList>
#include <QString>
#include <functional>

namespace ov {

/// 极简精确匹配路由表（本项目 API 路径全部固定，无需路径参数）。
/// dispatch 返回 true 表示命中并已填充 response；未命中返回 false，由调用方回退到静态文件或 404。
class Router {
public:
    using Handler = std::function<HttpResponse(const HttpRequest &)>;

    void add(const QString &method, const QString &path, Handler handler);
    bool dispatch(const HttpRequest &request, HttpResponse *response) const;
    /// 路径是否已注册（用于区分 404 / 405）。
    bool hasPath(const QString &path) const;
    int routeCount() const;

private:
    struct Entry {
        QString method;
        QString path;
        Handler handler;
    };
    QList<Entry> m_routes;
};

} // namespace ov
