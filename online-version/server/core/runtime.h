// ============================================================
// core/runtime.h
// 职责：基础设施：运行配置、日志、运行时状态
// 约定：全局单例需线程安全，测试可通过 reset 钩子重置
// ============================================================
#pragma once

#include <QDateTime>
#include <QObject>
#include <QString>

namespace ov {

/// 进程级运行态：服务监听状态、请求计数、路径信息。
/// API（/api/admin/overview）与 Qt6 桌面控制台读取同一份数据，避免两边口径不一致。
class ServerRuntime : public QObject {
    Q_OBJECT
public:
    static ServerRuntime &instance();

    QDateTime processStartedAt() const { return m_processStartedAt; }
    qint64 uptimeSeconds() const;

    void setServiceState(bool listening, const QString &host, quint16 port);
    bool listening() const { return m_listening; }
    QString listenHost() const { return m_host; }
    quint16 listenPort() const { return m_port; }

    void recordRequest(int status);
    qint64 requestCount() const { return m_requests; }
    qint64 errorCount() const { return m_errors; }
    void resetCounters();

    void setPaths(const QString &webRoot, const QString &dbPath, const QString &logDir);
    QString webRoot() const { return m_webRoot; }
    QString dbPath() const { return m_dbPath; }
    QString logDir() const { return m_logDir; }

    void setVersion(const QString &version);
    QString version() const { return m_version; }

signals:
    void serviceStateChanged(bool listening);
    void requestRecorded(int status);

private:
    ServerRuntime();

    QDateTime m_processStartedAt;
    bool m_listening = false;
    QString m_host;
    quint16 m_port = 0;
    qint64 m_requests = 0;
    qint64 m_errors = 0;
    QString m_webRoot;
    QString m_dbPath;
    QString m_logDir;
    QString m_version = QStringLiteral("2.0.0");
};

} // namespace ov
