// ============================================================
// core/config.h
// 职责：基础设施：运行配置、日志、运行时状态
// 约定：全局单例需线程安全，测试可通过 reset 钩子重置
// ============================================================
#pragma once

#include <QString>

namespace ov {

/// 运行期目录约定（可由命令行覆盖）。
/// 目录结构：<root>/web（前端）、<root>/data（数据库与配置）、<root>/logs（日志）。
struct AppPaths
{
    QString projectRoot;
    QString webRoot;
    QString dataDir;
    QString dbPath;
    QString logDir;
    QString configFile;

    /// 解析并补全绝对路径；explicitWebRoot 非空时不自动探测。
    static AppPaths resolve(const QString &explicitWebRoot = QString(),
                            const QString &explicitDbPath = QString());
    /// 创建 data/ 与 logs/（幂等）。
    bool ensureDirectories(QString *errorMessage = nullptr) const;
    /// 是否找到了合法的前端目录（含 login.html）。
    bool isValid(QString *errorMessage = nullptr) const;
};

/// 持久化设置（data/config.json）：服务监听参数与控制台偏好。
struct AppSettings
{
    QString host = QStringLiteral("0.0.0.0");
    quint16 port = 8080;
    bool autoStartService = true;   ///< 桌面控制台启动后自动拉起 HTTP 服务
    bool openBrowserOnStart = false; ///< 服务就绪后自动打开浏览器
    /// 站点模式："app" = 完整签到应用；"review" = 审核期只开放个人空间 /space/。
    QString siteMode = QStringLiteral("app");
    /// 运行档位："local" = 本地测试（127.0.0.1:8080，完整应用）；
    ///           "public" = 公网审核（0.0.0.0:80，只开个人空间）。
    QString profile = QStringLiteral("local");
    /// 可信反向代理（逗号分隔的 IP 或 IPv4 CIDR）。只有来自这些地址的请求才采信
    /// X-Forwarded-For / X-Real-IP；默认信任本机回环（cpolar 等隧道客户端跑在本机）。
    QString trustedProxies = QStringLiteral("127.0.0.1, ::1");

    /// 是否处于审核模式。
    bool isReviewMode() const { return siteMode.compare(QStringLiteral("review"), Qt::CaseInsensitive) == 0; }

    /// 读取配置；文件不存在或损坏时返回默认值（不报错，只在 errorMessage 里说明）。
    static AppSettings load(const AppPaths &paths, QString *errorMessage = nullptr);
    /// 原子写回配置（先写临时文件再替换）。
    bool save(const AppPaths &paths, QString *errorMessage = nullptr) const;

    /// 校验 host/port，返回中文错误信息；合法返回空串。
    QString validate() const;
};

} // namespace ov
