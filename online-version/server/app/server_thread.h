// ============================================================
// app/server_thread.h
// 职责：应用装配：启动参数、依赖注入、生命周期
// ============================================================
#pragma once

// ============================================================
// ServerThread：把 HTTP 服务放进独立线程。
//
// 为什么必须这样：
//   桌面控制台与 HTTP 服务共用同一个 GUI 线程时，任何一个慢请求
//   （12 MB 的楼体 SVG、CSV 导出、数据库备份）都会让窗口失去响应，
//   Windows 会判定 AppHang 并强制结束进程。
//   放到独立线程后，HTTP 再慢也不影响界面；反之界面卡顿也不影响签到。
//
// 线程内的数据库连接是这个线程私有的（SQLite WAL 支持多连接），
// 与控制台自己那一条连接互不干扰。
// ============================================================

#include <QThread>
#include <QString>

namespace ov::app {

class ServerThread : public QThread {
    Q_OBJECT
public:
    struct Config
    {
        QString dbPath;
        QString webRoot;
        QString host;
        quint16 port = 8080;
        qint64 maxBodyBytes = 8 * 1024 * 1024;
        /// "app" 或 "review"（审核模式只开放 /space/）
        QString siteMode = QStringLiteral("app");
        /// 可信反向代理（逗号分隔 IP / IPv4 CIDR），决定是否采信转发头
        QString trustedProxies = QStringLiteral("127.0.0.1, ::1");
    };

    explicit ServerThread(const Config &config, QObject *parent = nullptr);
    ~ServerThread() override;

    /// 线程内实际监听的端口（listen 成功后才有值）。
    quint16 listeningPort() const { return m_port; }

    void run() override;

signals:
    void listening(quint16 port);
    void failed(const QString &message);

private:
    Config m_config;
    quint16 m_port = 0;
};

} // namespace ov::app
