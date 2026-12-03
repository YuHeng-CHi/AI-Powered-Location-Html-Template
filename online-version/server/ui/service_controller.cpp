// ============================================================
// ui/service_controller.cpp
// 职责：业务用例实现
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#include "service_controller.h"

#include "app/server_thread.h"
#include "core/logging.h"
#include "core/runtime.h"
#include "db/database.h"
#include "db/repository.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QTimer>

namespace ov::ui {

ServiceController::ServiceController(const AppPaths &paths, QObject *parent)
    : QObject(parent)
    , m_paths(paths)
{
}

ServiceController::~ServiceController()
{
    stopService();
    closeDatabase();
}

bool ServiceController::openDatabase(QString *errorMessage)
{
    if (m_database)
        return true;

    auto database = std::make_unique<Database>();
    if (!database->open(m_paths.dbPath, errorMessage))
        return false;

    m_database = std::move(database);
    m_repository = std::make_unique<Repository>(*m_database);

    ServerRuntime::instance().setPaths(m_paths.webRoot, m_paths.dbPath, m_paths.logDir);
    qInfo().noquote() << "控制台数据库已打开：" << m_paths.dbPath;
    emit databaseStateChanged(true);
    return true;
}

void ServiceController::closeDatabase()
{
    if (!m_database)
        return;
    stopService();
    m_repository.reset();
    m_database.reset();
    qInfo().noquote() << "控制台数据库已关闭";
    emit databaseStateChanged(false);
}

bool ServiceController::databaseOpen() const
{
    return m_database != nullptr;
}

bool ServiceController::startService(const QString &host, quint16 port, QString *errorMessage)
{
    stopService();

    if (!m_database) {
        if (errorMessage)
            *errorMessage = QStringLiteral("数据库尚未打开，无法启动服务");
        return false;
    }

    app::ServerThread::Config config;
    config.dbPath = m_paths.dbPath;
    config.webRoot = m_paths.webRoot;
    config.host = host;
    config.port = port;
    config.siteMode = m_siteMode;
    // 可信代理只在服务启动时读一次：改配置后重启服务即可生效
    config.trustedProxies = AppSettings::load(m_paths).trustedProxies;

    auto *thread = new app::ServerThread(config, this);

    // 用局部事件循环等待线程回报"监听成功 / 失败"，避免界面卡住却看不到原因。
    QEventLoop loop;
    QString failure;
    bool started = false;

    connect(thread, &app::ServerThread::listening, &loop,
            [&](quint16 listeningPort) {
                started = true;
                m_port = listeningPort;
                m_host = host;
                loop.quit();
            },
            Qt::QueuedConnection);
    connect(thread, &app::ServerThread::failed, &loop,
            [&](const QString &message) {
                failure = message;
                loop.quit();
            },
            Qt::QueuedConnection);

    QTimer timeout;
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, &loop, [&]() { loop.quit(); });

    thread->start();
    timeout.start(10000); // 10 秒内必须给出结果，否则视为启动失败
    if (!started && !thread->isFinished())
        loop.exec();

    // 线程可能在 loop.exec() 之前就失败退出：此时 failed 信号还在队列里，
    // 处理一次事件把它取出来，避免只报"启动超时"而丢掉真实原因。
    if (!started && failure.isEmpty() && thread->isFinished())
        QCoreApplication::processEvents();

    if (!started) {
        // 线程可能已经失败退出，也可能只是没赶上超时：统一回收
        thread->quit();
        thread->wait(3000);
        thread->deleteLater();
        if (errorMessage) {
            *errorMessage = failure.isEmpty()
                ? QStringLiteral("启动超时（10 秒内未开始监听）")
                : failure;
        }
        return false;
    }

    m_thread = thread;
    qInfo().noquote() << QStringLiteral("服务线程已就绪：%1:%2").arg(host).arg(m_port);
    emit serviceStateChanged(true);
    return true;
}

void ServiceController::stopService()
{
    if (!m_thread)
        return;

    m_thread->quit();
    if (!m_thread->wait(5000)) {
        qWarning().noquote() << "服务线程未在 5 秒内退出，强制终止";
        m_thread->terminate();
        m_thread->wait(2000);
    }
    m_thread->deleteLater();
    m_thread = nullptr;
    m_host.clear();
    m_port = 0;
    ServerRuntime::instance().setServiceState(false, QString(), 0);

    qInfo().noquote() << "服务已停止";
    emit serviceStateChanged(false);
}

bool ServiceController::serviceRunning() const
{
    return m_thread != nullptr && m_thread->isRunning();
}

bool ServiceController::backupDatabase(QString *savedPath, QString *errorMessage)
{
    if (!m_database) {
        if (errorMessage)
            *errorMessage = QStringLiteral("数据库尚未打开");
        return false;
    }

    const QDir dataDir = QFileInfo(m_paths.dbPath).absoluteDir();
    QDir backupDir(dataDir.filePath(QStringLiteral("backups")));
    if (!backupDir.exists() && !QDir().mkpath(backupDir.absolutePath())) {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法创建备份目录：") + backupDir.absolutePath();
        return false;
    }

    const QString fileName = QStringLiteral("attendance-%1.db")
                                 .arg(QDateTime::currentDateTime().toString(
                                     QStringLiteral("yyyyMMdd-HHmmss")));
    const QString target = backupDir.filePath(fileName);
    if (!m_database->backupTo(target, errorMessage))
        return false;

    qInfo().noquote() << "数据库已备份：" << target;
    if (savedPath)
        *savedPath = target;
    return true;
}

} // namespace ov::ui
