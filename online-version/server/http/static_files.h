// ============================================================
// http/static_files.h
// 职责：HTTP 协议层：连接、报文解析、限流、静态文件、响应渲染
// 约定：本层只做协议与限流，不承载业务规则
// ============================================================
#pragma once

#include "http_types.h"

#include <QString>

namespace ov {

/// 站点模式。
///   App    —— 完整的签到应用：根路径进登录页，web 目录下所有资源可用。
///   Review —— 审核期：只对外提供 /space/ 个人空间，其它页面（登录、后台、前端脚本）
///             一律 404。这样对外暴露的 HTML 只有个人空间一页，不可能出现任何
///             注册/登录/学生相关字样。
enum class SiteMode {
    App,
    Review,
};

/// 静态文件服务：web 根目录下的文件、默认首页、MIME、目录穿越防护与安全响应头。
class StaticFileServer {
public:
    explicit StaticFileServer(const QString &rootDir,
                              const QString &defaultPage = QStringLiteral("login.html"),
                              SiteMode mode = SiteMode::App);

    /// 尝试提供静态文件。返回 true 表示已生成响应（200/302/403/404/405）；
    /// 返回 false 表示该请求不是静态文件请求（由 HttpServer 决定 404）。
    bool serve(const HttpRequest &request, HttpResponse *response) const;

    QString rootDir() const { return m_rootDir; }
    SiteMode mode() const { return m_mode; }

private:
    QString m_rootDir;
    QString m_defaultPage;
    SiteMode m_mode = SiteMode::App;
};

} // namespace ov
