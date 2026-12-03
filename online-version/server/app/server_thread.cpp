// ============================================================
// app/server_thread.cpp
// 职责：应用装配：启动参数、依赖注入、生命周期
// ============================================================
#include "server_thread.h"

#include <QTimer>

#include "api/api.h"
#include "app/services.h"
#include "core/logging.h"
#include "core/runtime.h"
#include "db/database.h"
#include "db/repository.h"
#include "http/client_address.h"
#include "http/http_server.h"
#include "http/router.h"
#include "http/static_files.h"
#include "service/staging_service.h"

namespace ov::app {

ServerThread::ServerThread(const Config &config, QObject *parent)
    : QThread(parent)
    , m_config(config)
{
    setObjectName(QStringLiteral("ov-http"));
}

ServerThread::~ServerThread()
{
    if (isRunning()) {
        quit();
        if (!wait(5000))
            terminate();
    }
}

void ServerThread::run()
{
    // 所有对象都在本线程内创建与销毁，遵守 Qt 的线程亲和性。
    Database database;
    QString error;
    if (!database.open(m_config.dbPath, &error)) {
        emit failed(QStringLiteral("数据库打开失败：") + error);
        return;
    }

    Repository repository(database);
    Services services(database, repository);

    Router router;
    installApiRoutes(router, services.context());

    const SiteMode siteMode = m_config.siteMode.compare(QStringLiteral("review"),
                                                       Qt::CaseInsensitive) == 0
        ? SiteMode::Review
        : SiteMode::App;
    StaticFileServer staticFiles(m_config.webRoot, QStringLiteral("login.html"), siteMode);
    qInfo().noquote() << QStringLiteral("静态站点模式：%1")
                             .arg(siteMode == SiteMode::Review ? QStringLiteral("review（仅开放 /space/）")
                                                               : QStringLiteral("app（完整应用）"));
    HttpServer server(&router, &staticFiles);
    server.setMaxBodyBytes(m_config.maxBodyBytes);
    server.setTrustedProxies(ov::http::parseTrustedProxies(m_config.trustedProxies));

    if (!server.listen(m_config.host, m_config.port, &error)) {
        qWarning().noquote() << "server thread: 监听失败：" << error;
        emit failed(error);
        database.close();
        return;
    }

    m_port = server.port();
    ServerRuntime::instance().setServiceState(true, m_config.host, m_port);
    qInfo().noquote() << QStringLiteral("服务已启动：http://%1:%2/（路由 %3 条，独立线程）")
                             .arg(m_config.host)
                             .arg(m_port)
                             .arg(router.routeCount());
    emit listening(m_port);

    // 空闲自动归档：每分钟看一眼暂存池，超过阈值就统一归档到场次
    QTimer archiver;
    archiver.setInterval(60 * 1000);
    QObject::connect(&archiver, &QTimer::timeout, &server, [&services]() {
        QString error;
        services.staging().sweepAuto(&error);
        if (!error.isEmpty())
            qWarning().noquote() << "staging: 自动归档失败：" << error;
    });
    archiver.start();

    exec(); // 本线程的事件循环：HTTP 请求全部在这里处理

    ServerRuntime::instance().setServiceState(false, QString(), 0);
    qInfo().noquote() << "服务已停止（线程退出）";
    database.close();
}

} // namespace ov::app
