#include "api/api.h"
#include "app/services.h"
#include "core/config.h"
#include "core/logging.h"
#include "core/runtime.h"
#include "db/database.h"
#include "db/repository.h"
#include "http/http_server.h"
#include "http/router.h"
#include "http/static_files.h"
#include "ui/main_window.h"
#include "ui/theme.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QTextStream>
#include <QTimeZone>

#include <cstring>

namespace {

QStringList lanAddresses()
{
    QStringList result;
    const auto all = QNetworkInterface::allAddresses();
    for (const QHostAddress &address : all) {
        if (address.protocol() != QAbstractSocket::IPv4Protocol || address.isLoopback())
            continue;
        result.append(address.toString());
    }
    return result;
}

QTextStream &console()
{
    static QTextStream stream(stdout);
    static bool initialized = false;
    if (!initialized) {
        stream.setEncoding(QStringConverter::Utf8);
        initialized = true;
    }
    return stream;
}

/// 在构造 QCoreApplication 之前先扫一遍参数：GUI 与 headless 用不同的 Application 类型。
bool wantsHeadless(int argc, char *argv[])
{
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (std::strcmp(arg, "--headless") == 0 || std::strcmp(arg, "-n") == 0)
            return true;
    }
    return false;
}

struct CommandLine {
    QString host;
    QString port;
    QString db;
    QString webRoot;
    QString tab;
    bool headless = false;
};

/// 控制台标签页名 → 序号（与 MainWindow 中 addTab 的顺序一致）。
int tabIndexFromName(const QString &name)
{
    static const QStringList names = {
        QStringLiteral("overview"),   QStringLiteral("logs"),       QStringLiteral("database"),
        QStringLiteral("students"),   QStringLiteral("sessions"),   QStringLiteral("attendance"),
        QStringLiteral("users"),      QStringLiteral("settings"),
    };
    bool ok = false;
    const int asNumber = name.toInt(&ok);
    if (ok)
        return asNumber;
    const int index = names.indexOf(name.trimmed().toLower());
    return index;
}

/// 公共参数（GUI 与 headless 各建一次 parser，避免 QCommandLineParser 与 app 生命周期耦合）。
void addCommonOptions(QCommandLineParser &parser)
{
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption hostOption(
        {QStringLiteral("H"), QStringLiteral("host")},
        QStringLiteral("监听地址（默认读 data/config.json，缺省 0.0.0.0）"), QStringLiteral("host"));
    const QCommandLineOption portOption({QStringLiteral("p"), QStringLiteral("port")},
                                        QStringLiteral("监听端口（默认读 data/config.json，缺省 8080）"),
                                        QStringLiteral("port"));
    const QCommandLineOption dbOption(
        {QStringLiteral("d"), QStringLiteral("db")},
        QStringLiteral("SQLite 数据库路径（默认 <项目根>/data/attendance.db）"), QStringLiteral("path"));
    const QCommandLineOption webOption({QStringLiteral("w"), QStringLiteral("web-root")},
                                       QStringLiteral("前端静态文件目录（默认自动查找）"),
                                       QStringLiteral("dir"));
    const QCommandLineOption headlessOption(
        {QStringLiteral("n"), QStringLiteral("headless")},
        QStringLiteral("无界面模式：纯后端进程，适合服务器部署 / 开机自启"));
    const QCommandLineOption tabOption(
        {QStringLiteral("t"), QStringLiteral("tab")},
        QStringLiteral("桌面控制台启动时打开的标签页"
                       "（overview/logs/database/students/sessions/attendance/users/settings 或序号）"),
        QStringLiteral("page"));
    parser.addOption(hostOption);
    parser.addOption(portOption);
    parser.addOption(dbOption);
    parser.addOption(webOption);
    parser.addOption(headlessOption);
    parser.addOption(tabOption);
}

/// 必须在 parser.process(app) 之后调用，否则读到的是空值。
void readCommonOptions(const QCommandLineParser &parser, CommandLine *out)
{
    out->host = parser.value(QStringLiteral("host"));
    out->port = parser.value(QStringLiteral("port"));
    out->db = parser.value(QStringLiteral("db"));
    out->webRoot = parser.value(QStringLiteral("web-root"));
    out->tab = parser.value(QStringLiteral("tab"));
    out->headless = parser.isSet(QStringLiteral("headless"));
}

/// 解析路径 + 目录 + 日志 + 运行态，失败时把原因写进 errorMessage。
bool prepareEnvironment(const CommandLine &cmd, ov::AppPaths *paths, QString *errorMessage)
{
    *paths = ov::AppPaths::resolve(cmd.webRoot, cmd.db);
    if (!paths->isValid(errorMessage))
        return false;
    if (!paths->ensureDirectories(errorMessage))
        return false;

    ov::installLogging(paths->logDir);
    ov::ServerRuntime::instance().setPaths(paths->webRoot, paths->dbPath, paths->logDir);
    ov::ServerRuntime::instance().setVersion(QString::fromLatin1(ov::kAppVersion));
    return true;
}

/// 应用命令行对持久化设置的覆盖，并校验结果。
bool resolveSettings(const CommandLine &cmd, const ov::AppPaths &paths, ov::AppSettings *settings,
                     QString *errorMessage)
{
    *settings = ov::AppSettings::load(paths);
    if (!cmd.host.trimmed().isEmpty())
        settings->host = cmd.host.trimmed();
    if (!cmd.port.trimmed().isEmpty()) {
        bool ok = false;
        const uint port = cmd.port.toUInt(&ok);
        if (!ok || port == 0 || port > 65535) {
            *errorMessage = QStringLiteral("端口无效：") + cmd.port;
            return false;
        }
        settings->port = static_cast<quint16>(port);
    }
    *errorMessage = settings->validate();
    return errorMessage->isEmpty();
}

// ============================================================
// 无界面模式（服务器部署）
// ============================================================

int runHeadless(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("class-checkin-online"));
    QCoreApplication::setApplicationVersion(QString::fromLatin1(ov::kAppVersion));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("课堂签到小助手 · 正式发布版后端（C++ / Qt6 / SQLite）"));
    addCommonOptions(parser);
    parser.process(app);
    CommandLine cmd;
    readCommonOptions(parser, &cmd);

    QTextStream &out = console();

    ov::AppPaths paths;
    QString pathError;
    if (!prepareEnvironment(cmd, &paths, &pathError)) {
        out << "错误：" << pathError << Qt::endl;
        return 2;
    }

    ov::AppSettings settings;
    if (!resolveSettings(cmd, paths, &settings, &pathError)) {
        out << "错误：" << pathError << Qt::endl;
        return 2;
    }

    ov::Database database;
    QString databaseError;
    if (!database.open(paths.dbPath, &databaseError)) {
        out << "错误：数据库初始化失败：" << databaseError << Qt::endl;
        return 4;
    }
    ov::Repository repository(database);

    // 业务服务 + 请求上下文：headless 与桌面控制台共用同一套装配
    ov::app::Services services(database, repository);

    ov::Router router;
    ov::installApiRoutes(router, services.context());

    ov::StaticFileServer staticFiles(paths.webRoot, QStringLiteral("login.html"));
    ov::HttpServer server(&router, &staticFiles);
    server.setMaxBodyBytes(8 * 1024 * 1024);

    QString listenError;
    if (!server.listen(settings.host, settings.port, &listenError)) {
        out << "错误：监听失败：" << listenError << Qt::endl;
        database.close();
        return 5;
    }
    ov::ServerRuntime::instance().setServiceState(true, settings.host, server.port());

    out << Qt::endl;
    out << "==============================================================" << Qt::endl;
    out << "  课堂签到小助手 · 正式发布版（无界面模式）" << Qt::endl;
    out << "--------------------------------------------------------------" << Qt::endl;
    out << "  版本     : " << QString::fromLatin1(ov::kAppVersion) << Qt::endl;
    out << "  本机访问 : http://127.0.0.1:" << server.port() << "/" << Qt::endl;
    for (const QString &address : lanAddresses())
        out << "  局域网   : http://" << address << ":" << server.port()
            << "/  （手机同 WiFi 可用）" << Qt::endl;
    out << "  后台管理 : http://127.0.0.1:" << server.port() << "/admin.html" << Qt::endl;
    out << "  静态目录 : " << paths.webRoot << Qt::endl;
    out << "  数据库   : " << paths.dbPath << Qt::endl;
    out << "  日志目录 : " << paths.logDir << Qt::endl;
    out << "  路由数量 : " << router.routeCount() << Qt::endl;
    out << "==============================================================" << Qt::endl;
    out << Qt::flush;

    qInfo().noquote() << QStringLiteral("服务已监听 %1:%2").arg(settings.host).arg(server.port());

    const int exitCode = app.exec();
    qInfo().noquote() << "服务退出，关闭数据库";
    ov::ServerRuntime::instance().setServiceState(false, QString(), 0);
    database.close();
    return exitCode;
}

// ============================================================
// 桌面控制台模式（默认）
// ============================================================

int runGui(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("class-checkin-online"));
    QApplication::setApplicationVersion(QString::fromLatin1(ov::kAppVersion));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("课堂签到小助手 · 服务端控制台（可视化数据库 / 日志 / 一键启动）"));
    addCommonOptions(parser);
    parser.process(app);
    CommandLine cmd;
    readCommonOptions(parser, &cmd);

    ov::AppPaths paths;
    QString error;
    if (!prepareEnvironment(cmd, &paths, &error)) {
        QTextStream(stderr) << "错误：" << error << Qt::endl;
        return 2;
    }

    ov::AppSettings settings;
    if (!resolveSettings(cmd, paths, &settings, &error)) {
        QTextStream(stderr) << "错误：" << error << Qt::endl;
        return 2;
    }

    app.setStyleSheet(ov::ui::styleSheet());

    const int startTab = cmd.tab.isEmpty() ? 0 : tabIndexFromName(cmd.tab);
    ov::ui::MainWindow window(paths, settings, startTab);
    window.show();

    return app.exec();
}

} // namespace

int main(int argc, char *argv[])
{
    if (wantsHeadless(argc, argv))
        return runHeadless(argc, argv);
    return runGui(argc, argv);
}
