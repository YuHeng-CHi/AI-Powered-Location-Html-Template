// ============================================================
// core/config.cpp
// 职责：基础设施：运行配置、日志、运行时状态
// 约定：全局单例需线程安全，测试可通过 reset 钩子重置
// ============================================================
#include "config.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTextStream>

namespace {

bool hasLoginPage(const QString &dir)
{
    if (dir.isEmpty())
        return false;
    return QFileInfo(QDir(dir).filePath(QStringLiteral("login.html"))).isFile();
}

/// 依次尝试：程序目录下的 web / ../web / ../../web，当前目录下的 web / online-version/web。
QString locateWebRoot()
{
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        QDir(appDir).filePath(QStringLiteral("web")),
        QDir(appDir).filePath(QStringLiteral("../web")),
        QDir(appDir).filePath(QStringLiteral("../../web")),
        QDir::current().filePath(QStringLiteral("web")),
        QDir::current().filePath(QStringLiteral("online-version/web")),
        QDir::current().filePath(QStringLiteral("../web")),
    };
    for (const QString &candidate : candidates) {
        if (hasLoginPage(candidate))
            return QFileInfo(candidate).absoluteFilePath();
    }
    return {};
}

} // namespace

namespace ov {

AppPaths AppPaths::resolve(const QString &explicitWebRoot, const QString &explicitDbPath)
{
    AppPaths paths;

    QString webRoot = explicitWebRoot.trimmed().isEmpty() ? locateWebRoot()
                                                          : QFileInfo(explicitWebRoot).absoluteFilePath();
    paths.webRoot = webRoot;

    // 项目根：web 的上一级；找不到 web 时退化为可执行文件上两级。
    if (!webRoot.isEmpty()) {
        paths.projectRoot = QFileInfo(webRoot).absolutePath();
    } else {
        paths.projectRoot = QFileInfo(QCoreApplication::applicationDirPath())
                                .absolutePath(); // 去掉 exe 所在目录
    }

    paths.dataDir = QDir(paths.projectRoot).filePath(QStringLiteral("data"));
    paths.logDir = QDir(paths.projectRoot).filePath(QStringLiteral("logs"));
    paths.configFile = QDir(paths.dataDir).filePath(QStringLiteral("config.json"));
    paths.dbPath = explicitDbPath.trimmed().isEmpty()
        ? QDir(paths.dataDir).filePath(QStringLiteral("attendance.db"))
        : QFileInfo(explicitDbPath).absoluteFilePath();
    return paths;
}

bool AppPaths::ensureDirectories(QString *errorMessage) const
{
    const QStringList dirs = {
        dataDir, logDir, QFileInfo(dbPath).absolutePath(),
    };
    for (const QString &dir : dirs) {
        if (dir.isEmpty())
            continue;
        if (!QDir().mkpath(dir)) {
            if (errorMessage)
                *errorMessage = QStringLiteral("无法创建目录：") + dir;
            return false;
        }
    }
    return true;
}

bool AppPaths::isValid(QString *errorMessage) const
{
    if (webRoot.isEmpty() || !hasLoginPage(webRoot)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("找不到前端静态目录（需要包含 login.html 的 web 目录）。"
                                           "请用 --web-root <dir> 指定。");
        }
        return false;
    }
    return true;
}

QString AppSettings::validate() const
{
    if (host.trimmed().isEmpty())
        return QStringLiteral("监听地址不能为空（可用 0.0.0.0 表示全部网卡）");
    if (port == 0)
        return QStringLiteral("端口必须是 1-65535 之间的整数");
    return {};
}

AppSettings AppSettings::load(const AppPaths &paths, QString *errorMessage)
{
    AppSettings settings;
    const QString path = paths.configFile;
    QFile file(path);
    if (!file.exists())
        return settings;
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法读取配置文件：") + path;
        return settings;
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("配置文件格式错误，已使用默认设置：") + path;
        return settings;
    }

    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("host")).isString())
        settings.host = root.value(QStringLiteral("host")).toString();
    const QJsonValue portValue = root.value(QStringLiteral("port"));
    if (portValue.isDouble()) {
        const int port = portValue.toInt();
        if (port > 0 && port <= 65535)
            settings.port = static_cast<quint16>(port);
    }
    if (root.value(QStringLiteral("autoStartService")).isBool())
        settings.autoStartService = root.value(QStringLiteral("autoStartService")).toBool();
    if (root.value(QStringLiteral("openBrowserOnStart")).isBool())
        settings.openBrowserOnStart = root.value(QStringLiteral("openBrowserOnStart")).toBool();
    if (root.value(QStringLiteral("profile")).isString()) {
        const QString profile = root.value(QStringLiteral("profile")).toString().trimmed().toLower();
        if (profile == QLatin1String("local") || profile == QLatin1String("public"))
            settings.profile = profile;
    }
    if (root.value(QStringLiteral("trustedProxies")).isString())
        settings.trustedProxies = root.value(QStringLiteral("trustedProxies")).toString().trimmed();
    if (root.value(QStringLiteral("siteMode")).isString()) {
        const QString mode = root.value(QStringLiteral("siteMode")).toString().trimmed().toLower();
        if (mode == QLatin1String("app") || mode == QLatin1String("review"))
            settings.siteMode = mode;
    }
    return settings;
}

bool AppSettings::save(const AppPaths &paths, QString *errorMessage) const
{
    if (!QDir().mkpath(paths.dataDir)) {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法创建目录：") + paths.dataDir;
        return false;
    }

    QJsonObject root;
    root.insert(QStringLiteral("host"), host);
    root.insert(QStringLiteral("port"), static_cast<int>(port));
    root.insert(QStringLiteral("autoStartService"), autoStartService);
    root.insert(QStringLiteral("openBrowserOnStart"), openBrowserOnStart);
    root.insert(QStringLiteral("siteMode"), siteMode);
    root.insert(QStringLiteral("profile"), profile);
    root.insert(QStringLiteral("trustedProxies"), trustedProxies);

    QSaveFile file(paths.configFile);
    if (!file.open(QIODevice::WriteOnly)) {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法写入配置文件：") + paths.configFile;
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("保存配置失败：") + paths.configFile;
        return false;
    }
    return true;
}

} // namespace ov
