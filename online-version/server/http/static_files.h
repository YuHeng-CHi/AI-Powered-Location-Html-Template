#pragma once

#include "http_types.h"

#include <QString>

namespace ov {

/// 静态文件服务：web 根目录下的文件、默认首页、MIME、目录穿越防护与安全响应头。
class StaticFileServer {
public:
    explicit StaticFileServer(const QString &rootDir,
                              const QString &defaultPage = QStringLiteral("login.html"));

    /// 尝试提供静态文件。返回 true 表示已生成响应（200/302/403/404/405）；
    /// 返回 false 表示该请求不是静态文件请求（由 HttpServer 决定 404）。
    bool serve(const HttpRequest &request, HttpResponse *response) const;

    QString rootDir() const { return m_rootDir; }

private:
    QString m_rootDir;
    QString m_defaultPage;
};

} // namespace ov
