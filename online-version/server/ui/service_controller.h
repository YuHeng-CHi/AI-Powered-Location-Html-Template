// ============================================================
// ui/service_controller.h
// 职责：业务用例实现
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#pragma once

#include "core/config.h"

#include <QObject>
#include <QString>

#include <memory>

namespace ov {

class Database;
class Repository;

namespace app {
class ServerThread;
}

namespace ui {

/// 服务生命周期管理。
///
/// 关键设计：HTTP 服务跑在 **独立线程**（app::ServerThread），控制台自己那条
/// 数据库连接只服务于界面。这样：
///   - 慢请求（12 MB SVG / CSV 导出 / 备份）不会冻结窗口；
///   - 启动、停止服务不会销毁正在处理请求的 socket；
///   - 界面浏览数据与服务端写入互不阻塞（SQLite WAL）。
class ServiceController : public QObject {
    Q_OBJECT
public:
    explicit ServiceController(const AppPaths &paths, QObject *parent = nullptr);
    ~ServiceController() override;

    const AppPaths &paths() const { return m_paths; }

    /// 打开控制台自己使用的数据库连接（与 HTTP 线程分离）。
    bool openDatabase(QString *errorMessage);
    void closeDatabase();
    bool databaseOpen() const;

    Database *database() const { return m_database.get(); }
    Repository *repository() const { return m_repository.get(); }

    /// 启动 HTTP 服务线程；返回时已确定监听成功或失败。
    bool startService(const QString &host, quint16 port, QString *errorMessage);
    /// 停止服务线程（优雅退出，等待线程结束）。
    void stopService();
    bool serviceRunning() const;
    quint16 servicePort() const { return m_port; }
    QString serviceHost() const { return m_host; }

    /// 站点模式："app"（完整应用）或 "review"（审核模式，只开放 /space/）。
    void setSiteMode(const QString &mode) { m_siteMode = mode.trimmed().toLower(); }
    QString siteMode() const { return m_siteMode; }

    /// 备份当前数据库到 data/backups/。
    bool backupDatabase(QString *savedPath, QString *errorMessage);

signals:
    void databaseStateChanged(bool open);
    void serviceStateChanged(bool running);

private:
    AppPaths m_paths;
    std::unique_ptr<Database> m_database;
    std::unique_ptr<Repository> m_repository;
    app::ServerThread *m_thread = nullptr;
    QString m_host;
    QString m_siteMode = QStringLiteral("app");
    quint16 m_port = 0;
};

} // namespace ui
} // namespace ov
