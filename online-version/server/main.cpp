// ============================================================
// main.cpp
// 职责：进程入口：解析命令行 → 初始化日志/数据库/服务 → 装配桌面控制台与服务端
// ============================================================
#include "api/api.h"
#include "app/services.h"
#include "core/config.h"
#include "core/logging.h"
#include "core/runtime.h"
#include "db/database.h"
#include "db/repository.h"
#include "http/client_address.h"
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

#include <QRandomGenerator>

#include <algorithm>
#include <cstring>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

/// Windows 控制台的默认代码页是 GBK，而程序输出的是 UTF-8，
/// 不切代码页就会出现「鍛 y 埗鑒鋸…」这种乱码。
/// hideIfOwned：GUI 模式下，如果这个控制台是本进程独占的（双击 exe 启动），
/// 直接把它藏起来——用户只看窗口，不需要看一个黑框。
/// 从 cmd / 启动.bat 启动时控制台是共享的，不能藏，否则会把用户的终端一起藏掉。
void prepareConsole()
{
#ifdef Q_OS_WIN
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
}

/// 隐藏控制台窗口（GUI 模式）。
/// force=false：只在控制台是本进程独占时才藏（双击 exe），避免把用户自己的终端藏掉；
/// force=true：启动脚本显式要求（--hide-console），控制台是批处理/父进程的也照藏。
void hideConsoleWindow(bool force)
{
#ifdef Q_OS_WIN
    const HWND handle = GetConsoleWindow();
    if (!handle)
        return;
    DWORD owners[8] = {0};
    if (force || GetConsoleProcessList(owners, 8) <= 1)
        ShowWindow(handle, SW_HIDE);
#else
    Q_UNUSED(force);
#endif
}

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
    QString siteMode; ///< app / review，空表示沿用 config.json
    bool headless = false;
    bool keepConsole = false; ///< GUI 模式也保留控制台窗口（排错用）
    bool hideConsole = false; ///< GUI 模式立刻隐藏控制台（启动脚本用）
};

/// 控制台页名 → 侧边导航行号（与 MainWindow::NavRow 一致）。
/// 数字按旧版 8 页签顺序兼容映射，名字按新版导航（overview/sessions/attendance/wps/...）。
int tabIndexFromName(const QString &name)
{
    static const QStringList names = {
        QStringLiteral("overview"),   QStringLiteral("sessions"), QStringLiteral("attendance"),
        QStringLiteral("wps"),        QStringLiteral("students"), QStringLiteral("users"),
        QStringLiteral("database"),   QStringLiteral("logs"),     QStringLiteral("settings"),
    };
    bool ok = false;
    const int legacy = name.toInt(&ok);
    if (ok) {
        switch (legacy) {
        case 1:  return ov::ui::MainWindow::RowLogs;
        case 2:  return ov::ui::MainWindow::RowDatabase;
        case 3:  return ov::ui::MainWindow::RowStudents;
        case 4:  return ov::ui::MainWindow::RowSessions;
        case 5:  return ov::ui::MainWindow::RowAttendance;
        case 6:  return ov::ui::MainWindow::RowUsers;
        case 7:  return ov::ui::MainWindow::RowSettings;
        default: return ov::ui::MainWindow::RowOverview;
        }
    }
    const int index = names.indexOf(name.trimmed().toLower());
    return index < 0 ? ov::ui::MainWindow::RowOverview : index;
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
    const QCommandLineOption siteModeOption(
        QStringLiteral("site-mode"),
        QStringLiteral("站点模式：app = 完整签到应用；review = 审核期，只对外提供 /space/ 个人空间。"
                       "缺省读 data/config.json 的 siteMode"),
        QStringLiteral("mode"));
    parser.addOption(hostOption);
    parser.addOption(portOption);
    parser.addOption(dbOption);
    parser.addOption(webOption);
    parser.addOption(headlessOption);
    parser.addOption(tabOption);
    const QCommandLineOption keepConsoleOption(
        QStringLiteral("keep-console"),
        QStringLiteral("GUI 模式也保留控制台窗口（默认在双击启动时自动隐藏）"));
    const QCommandLineOption hideConsoleOption(
        QStringLiteral("hide-console"),
        QStringLiteral("GUI 模式立刻隐藏控制台窗口（启动脚本用；排错请用 --keep-console）"));
    parser.addOption(siteModeOption);
    parser.addOption(keepConsoleOption);
    parser.addOption(hideConsoleOption);
}

/// 必须在 parser.process(app) 之后调用，否则读到的是空值。
void readCommonOptions(const QCommandLineParser &parser, CommandLine *out)
{
    out->host = parser.value(QStringLiteral("host"));
    out->port = parser.value(QStringLiteral("port"));
    out->db = parser.value(QStringLiteral("db"));
    out->webRoot = parser.value(QStringLiteral("web-root"));
    out->tab = parser.value(QStringLiteral("tab"));
    out->siteMode = parser.value(QStringLiteral("site-mode")).trimmed().toLower();
    out->headless = parser.isSet(QStringLiteral("headless"));
    out->keepConsole = parser.isSet(QStringLiteral("keep-console"));
    out->hideConsole = parser.isSet(QStringLiteral("hide-console"));
}


/// 维护命令：打印/重置 WPS 表单回调地址（审核模式下后台页面不可用，用这个取）。
int runWpsWebhookInfo(int argc, char *argv[])
{
    prepareConsole();
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("class-checkin-online"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("WPS 表单回调地址"));
    CommandLine cmd;
    addCommonOptions(parser);
    const QCommandLineOption wpsOption(QStringLiteral("wps-webhook"),
                                       QStringLiteral("打印 WPS 表单回调地址"));
    const QCommandLineOption rotateOption(QStringLiteral("rotate"),
                                          QStringLiteral("重新生成回调令牌"));
    const QCommandLineOption bindCodeOption(QStringLiteral("wps-bind-code"),
                                            QStringLiteral("保存 WPS 弹窗显示的绑定码"),
                                            QStringLiteral("code"));
    parser.addOption(wpsOption);
    parser.addOption(rotateOption);
    parser.addOption(bindCodeOption);
    parser.process(app);
    readCommonOptions(parser, &cmd);

    QTextStream &out = console();
    ov::AppPaths paths = ov::AppPaths::resolve(cmd.webRoot, cmd.db);
    QString error;
    if (!paths.ensureDirectories(&error)) {
        out << "错误：" << error << Qt::endl;
        return 3;
    }

    ov::Database database;
    if (!database.open(paths.dbPath, &error)) {
        out << "错误：数据库打开失败：" << error << Qt::endl;
        return 4;
    }
    ov::Repository repository(database);

    QString token = repository.setting(QStringLiteral("wps.webhookToken"));
    if (token.isEmpty() || parser.isSet(rotateOption)) {
        token = QString::fromLatin1(QRandomGenerator::system()->generate64() != 0
                                        ? QByteArray::number(QRandomGenerator::system()->generate64(), 16)
                                        : QByteArray("fallback"));
        QByteArray raw(24, 0);
        for (int i = 0; i < raw.size(); ++i)
            raw[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
        token = QString::fromLatin1(raw.toHex());
        QString saveError;
        if (!repository.setSetting(QStringLiteral("wps.webhookToken"), token, &saveError)) {
            out << "错误：保存令牌失败：" << saveError << Qt::endl;
            return 5;
        }
        out << "（已生成新令牌，旧的立即失效）" << Qt::endl;
    }

    if (parser.isSet(bindCodeOption)) {
        QString saveError;
        if (!repository.setSetting(QStringLiteral("wps.bindCode"),
                                   parser.value(bindCodeOption).trimmed(), &saveError)) {
            out << "错误：保存绑定码失败：" << saveError << Qt::endl;
            return 6;
        }
        out << "已保存绑定码：" << parser.value(bindCodeOption).trimmed() << Qt::endl;
    }

    const QString pinned = repository.setting(QStringLiteral("wps.sessionId"));
    ov::AppSettings settings = ov::AppSettings::load(paths);
    const quint16 port = settings.port;

    out << Qt::endl;
    out << "==============================================================" << Qt::endl;
    out << "  WPS 表单数据推送（Webhook）" << Qt::endl;
    out << "--------------------------------------------------------------" << Qt::endl;
    out << "  令牌 : " << token << Qt::endl;
    out << "  路径 : /api/integrations/wps/webhook?token=" << token << Qt::endl;
    out << "  本机 : http://127.0.0.1:" << port << "/api/integrations/wps/webhook?token=" << token << Qt::endl;
    out << "  公网 : https://<你的域名或 cpolar 地址>/api/integrations/wps/webhook?token=" << token << Qt::endl;
    if (!pinned.isEmpty())
        out << "  固定场次 : #" << pinned << Qt::endl;
    out << "--------------------------------------------------------------" << Qt::endl;
    const QString savedBindCode = repository.setting(QStringLiteral("wps.bindCode"));
    out << "  用法：WPS 表单 → 设置 → 数据推送 → 粘贴上面的公网地址" << Qt::endl;
    out << "  绑定：地址后加 ?bind_code=<WPS 弹窗里那串数字>，或先跑" << Qt::endl;
    out << "        attendance_server.exe --wps-webhook --wps-bind-code <数字>" << Qt::endl;
    if (!savedBindCode.isEmpty())
        out << "  已存绑定码：" << savedBindCode << Qt::endl;
    out << "  换令牌：加 --rotate 再跑一次" << Qt::endl;
    out << "==============================================================" << Qt::endl;
    out << Qt::flush;

    database.close();
    return 0;
}

bool isWpsWebhookCommand(int argc, char *argv[])
{
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--wps-webhook") == 0)
            return true;
    }
    return false;
}

/// 生成便于口头/手抄的强密码（去掉 0/O/1/l/I 等易混字符）。
QString generateReadablePassword(int length = 16)
{
    static const QString alphabet = QStringLiteral("ABCDEFGHJKLMNPQRSTUVWXYZ"
                                                   "abcdefghijkmnopqrstuvwxyz"
                                                   "23456789");
    static const QString symbols = QStringLiteral("!@#$%^&*-_=+");
    QRandomGenerator *random = QRandomGenerator::system();
    QString result;
    result.reserve(length);
    for (int i = 0; i < length - 2; ++i)
        result.append(alphabet.at(random->bounded(alphabet.size())));
    // 保证至少一个数字、一个符号
    result.append(QStringLiteral("23456789").at(random->bounded(8)));
    result.append(symbols.at(random->bounded(symbols.size())));
    // 打散顺序，避免符号总在末尾
    for (int i = result.size() - 1; i > 0; --i) {
        const int j = random->bounded(i + 1);
        std::swap(result[i], result[j]);
    }
    return result;
}

/// 维护命令：重置管理员密码（忘记密码 / 首次部署）。
/// 用法：attendance_server.exe --reset-admin-password [--password 新密码] [--db 路径]
int runResetAdminPassword(int argc, char *argv[])
{
    prepareConsole();
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("class-checkin-online"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("重置管理员密码"));
    CommandLine cmd;
    addCommonOptions(parser);
    // 注意：不要把 -p 用作短名（已被 --port 占用）
    const QCommandLineOption resetOption(
        QStringLiteral("reset-admin-password"),
        QStringLiteral("重置管理员密码并退出"));
    const QCommandLineOption passwordOption(
        QStringLiteral("password"),
        QStringLiteral("直接指定新密码（不指定则随机生成）"), QStringLiteral("value"));
    const QCommandLineOption userOption({QStringLiteral("u"), QStringLiteral("user")},
                                        QStringLiteral("要重置的账号（默认 admin）"),
                                        QStringLiteral("name"), QStringLiteral("admin"));
    parser.addOption(resetOption);
    parser.addOption(passwordOption);
    parser.addOption(userOption);
    parser.process(app);
    readCommonOptions(parser, &cmd);

    QTextStream &out = console();

    ov::AppPaths paths = ov::AppPaths::resolve(cmd.webRoot, cmd.db);
    QString error;
    if (!paths.ensureDirectories(&error)) {
        out << "错误：" << error << Qt::endl;
        return 3;
    }

    ov::Database database;
    if (!database.open(paths.dbPath, &error)) {
        out << "错误：数据库打开失败：" << error << Qt::endl;
        return 4;
    }
    ov::Repository repository(database);

    const QString username = parser.value(userOption);
    QVector<ov::UserRow> users;
    if (!repository.listUsers(&users, &error)) {
        out << "错误：读取用户失败：" << error << Qt::endl;
        return 5;
    }

    qint64 targetId = 0;
    QString targetName;
    for (const ov::UserRow &user : users) {
        if (user.username == username) {
            targetId = user.id;
            targetName = user.username;
            break;
        }
    }
    if (targetId == 0) {
        for (const ov::UserRow &user : users) {
            if (user.role == QLatin1String("admin")) {
                targetId = user.id;
                targetName = user.username;
                break;
            }
        }
    }
    if (targetId == 0) {
        out << "错误：数据库里没有管理员账号，请先启动服务初始化数据库。" << Qt::endl;
        return 6;
    }

    QString password = parser.value(passwordOption);
    const bool generated = password.isEmpty();
    if (generated)
        password = generateReadablePassword();
    if (password.size() < 8) {
        out << "错误：密码至少 8 位。" << Qt::endl;
        return 7;
    }

    if (!repository.setUserPassword(targetId, password, &error)) {
        out << "错误：重置失败：" << error << Qt::endl;
        return 8;
    }
    repository.appendAudit(targetId, QStringLiteral("system"),
                           QStringLiteral("auth.reset_password"),
                           QStringLiteral("通过命令行重置密码"), QStringLiteral("local"), nullptr);

    out << Qt::endl;
    out << "==============================================================" << Qt::endl;
    out << "  管理员密码已重置" << Qt::endl;
    out << "--------------------------------------------------------------" << Qt::endl;
    out << "  账号   : " << targetName << Qt::endl;
    out << "  新密码 : " << password << (generated ? QStringLiteral("   （随机生成）") : QString()) << Qt::endl;
    out << "  数据库 : " << paths.dbPath << Qt::endl;
    out << "--------------------------------------------------------------" << Qt::endl;
    out << "  已清除该账号的全部登录凭证，请用新密码重新登录。" << Qt::endl;
    out << "  建议登录后在「系统设置」里改成你自己记得住的密码。" << Qt::endl;
    out << "==============================================================" << Qt::endl;
    out << Qt::flush;

    database.close();
    return 0;
}

bool isResetPasswordCommand(int argc, char *argv[])
{
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--reset-admin-password") == 0)
            return true;
    }
    return false;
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
    if (!cmd.siteMode.isEmpty()) {
        if (cmd.siteMode != QLatin1String("app") && cmd.siteMode != QLatin1String("review")) {
            *errorMessage = QStringLiteral("站点模式无效：%1（只能是 app 或 review）").arg(cmd.siteMode);
            return false;
        }
        settings->siteMode = cmd.siteMode;
    }
    *errorMessage = settings->validate();
    return errorMessage->isEmpty();
}

// ============================================================
// 无界面模式（服务器部署）
// ============================================================

int runHeadless(int argc, char *argv[])
{
    prepareConsole();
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

    const ov::SiteMode siteMode =
        settings.isReviewMode() ? ov::SiteMode::Review : ov::SiteMode::App;
    ov::StaticFileServer staticFiles(paths.webRoot, QStringLiteral("login.html"), siteMode);
    ov::HttpServer server(&router, &staticFiles);
    server.setMaxBodyBytes(8 * 1024 * 1024);
    server.setTrustedProxies(ov::http::parseTrustedProxies(settings.trustedProxies));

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
    if (siteMode == ov::SiteMode::Review) {
        out << "  站点模式 : 审核模式（只开放个人空间）" << Qt::endl;
        out << "  访问地址 : http://127.0.0.1:" << server.port() << "/space/" << Qt::endl;
        out << "  说明     : 登录页 / 后台页 / 前端脚本全部返回 404；" << Qt::endl;
        out << "             API 仍然可用（桌面控制台需要），页面上没有任何入口。" << Qt::endl;
    } else {
        out << "  后台管理 : http://127.0.0.1:" << server.port() << "/admin.html" << Qt::endl;
    }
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
    // 先切代码页再创建 QApplication：后面所有输出（含 Qt 的 qInfo）才是正常中文
    prepareConsole();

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

    // 控制台窗口：能早就早处理，别让黑框闪一下再消失。
    //   --keep-console 保留（排错）；--hide-console 无条件藏（启动脚本）；否则只在独占时藏（双击 exe）。
    if (cmd.keepConsole) {
        // 什么都不做：控制台保持可见，日志也照样打到窗口里
    } else if (cmd.hideConsole) {
        hideConsoleWindow(true);
    } else {
        hideConsoleWindow(false);
    }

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

    if (!cmd.keepConsole) {
        qInfo().noquote()
            << QStringLiteral("控制台窗口已隐藏：日志在控制台的「运行日志」页，也写入 %1")
                   .arg(paths.logDir);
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
    if (isResetPasswordCommand(argc, argv))
        return runResetAdminPassword(argc, argv);
    if (isWpsWebhookCommand(argc, argv))
        return runWpsWebhookInfo(argc, argv);
    if (wantsHeadless(argc, argv))
        return runHeadless(argc, argv);
    return runGui(argc, argv);
}
