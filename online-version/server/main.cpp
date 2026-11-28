#include "api/api.h"
#include "db/database.h"
#include "http/http_server.h"
#include "http/router.h"
#include "http/static_files.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QTextStream>

namespace {

bool looksLikeWebRoot(const QDir &dir)
{
    return dir.exists() && QFileInfo(dir.filePath(QStringLiteral("login.html"))).isFile();
}

QString locateWebRoot(const QString &explicitPath)
{
    if (!explicitPath.isEmpty()) {
        QDir dir(explicitPath);
        return looksLikeWebRoot(dir) ? dir.absolutePath() : QString();
    }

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
        QDir dir(candidate);
        if (looksLikeWebRoot(dir))
            return dir.absolutePath();
    }
    return {};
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

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("class-checkin-online"));
    QCoreApplication::setApplicationVersion(QStringLiteral("1.0.0"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("课堂签到小助手 · 联网版后端（C++ / Qt6 / SQLite）"));
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption hostOption({QStringLiteral("H"), QStringLiteral("host")},
                                        QStringLiteral("监听地址（默认 0.0.0.0）"),
                                        QStringLiteral("host"), QStringLiteral("0.0.0.0"));
    const QCommandLineOption portOption({QStringLiteral("p"), QStringLiteral("port")},
                                        QStringLiteral("监听端口（默认 8080）"),
                                        QStringLiteral("port"), QStringLiteral("8080"));
    const QCommandLineOption dbOption({QStringLiteral("d"), QStringLiteral("db")},
                                      QStringLiteral("SQLite 数据库路径（默认 <webRoot>/../data/attendance.db）"),
                                      QStringLiteral("path"));
    const QCommandLineOption webOption({QStringLiteral("w"), QStringLiteral("web-root")},
                                       QStringLiteral("前端静态文件目录（默认自动查找）"),
                                       QStringLiteral("dir"));
    parser.addOption(hostOption);
    parser.addOption(portOption);
    parser.addOption(dbOption);
    parser.addOption(webOption);
    parser.process(app);

    QTextStream &out = console();

    const QString webRoot = locateWebRoot(parser.value(webOption));
    if (webRoot.isEmpty()) {
        out << "错误：找不到前端静态目录（需要包含 login.html 的 web 目录）。" << Qt::endl
            << "请用 --web-root <dir> 指定，或确认 online-version/web 存在。" << Qt::endl;
        return 2;
    }

    QString dbPath = parser.value(dbOption);
    if (dbPath.isEmpty())
        dbPath = QDir(webRoot).absoluteFilePath(QStringLiteral("../data/attendance.db"));
    dbPath = QFileInfo(dbPath).absoluteFilePath();

    const QFileInfo dbInfo(dbPath);
    if (!QDir().mkpath(dbInfo.absolutePath())) {
        out << "错误：无法创建数据库目录 " << dbInfo.absolutePath() << Qt::endl;
        return 3;
    }

    bool portOk = false;
    const uint port = parser.value(portOption).toUInt(&portOk);
    if (!portOk || port == 0 || port > 65535) {
        out << "错误：端口无效 " << parser.value(portOption) << Qt::endl;
        return 2;
    }

    ov::Database database;
    QString databaseError;
    if (!database.open(dbPath, &databaseError)) {
        out << "错误：数据库初始化失败：" << databaseError << Qt::endl;
        return 4;
    }

    ov::Router router;
    ov::installApiRoutes(router, database);

    ov::StaticFileServer staticFiles(webRoot, QStringLiteral("login.html"));
    ov::HttpServer server(&router, &staticFiles);

    const QString host = parser.value(hostOption);
    QString listenError;
    if (!server.listen(host, static_cast<quint16>(port), &listenError)) {
        out << "错误：监听失败：" << listenError << Qt::endl;
        return 5;
    }

    out << Qt::endl;
    out << "==============================================================" << Qt::endl;
    out << "  课堂签到小助手 · 联网版后端已启动" << Qt::endl;
    out << "--------------------------------------------------------------" << Qt::endl;
    out << "  本机访问 : http://127.0.0.1:" << server.port() << "/" << Qt::endl;
    const QStringList lan = lanAddresses();
    for (const QString &address : lan)
        out << "  局域网   : http://" << address << ":" << server.port() << "/ （手机同 WiFi 可用）" << Qt::endl;
    out << "  静态目录 : " << webRoot << Qt::endl;
    out << "  数据库   : " << dbPath << Qt::endl;
    out << "  路由数量 : " << router.routeCount() << Qt::endl;
    out << "  演示账号 : teacher、admin（默认密码见 README，首次部署请立即修改）" << Qt::endl;
    out << "==============================================================" << Qt::endl;
    out << Qt::flush;

    const int exitCode = app.exec();
    database.close();
    return exitCode;
}
