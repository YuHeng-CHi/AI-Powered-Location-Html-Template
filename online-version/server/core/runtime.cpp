// ============================================================
// core/runtime.cpp
// 职责：基础设施：运行配置、日志、运行时状态
// 约定：全局单例需线程安全，测试可通过 reset 钩子重置
// ============================================================
#include "runtime.h"

#include <QMutex>

namespace ov {

namespace {

QMutex &runtimeMutex()
{
    static QMutex mutex;
    return mutex;
}

} // namespace

ServerRuntime &ServerRuntime::instance()
{
    static ServerRuntime runtime;
    return runtime;
}

ServerRuntime::ServerRuntime()
    : m_processStartedAt(QDateTime::currentDateTime())
{
}

qint64 ServerRuntime::uptimeSeconds() const
{
    return m_processStartedAt.secsTo(QDateTime::currentDateTime());
}

void ServerRuntime::setServiceState(bool listening, const QString &host, quint16 port)
{
    bool changed = false;
    {
        QMutexLocker locker(&runtimeMutex());
        changed = (m_listening != listening) || (m_port != port) || (m_host != host);
        m_listening = listening;
        m_host = host;
        m_port = port;
    }
    if (changed)
        emit serviceStateChanged(listening);
}

void ServerRuntime::recordRequest(int status)
{
    {
        QMutexLocker locker(&runtimeMutex());
        ++m_requests;
        if (status >= 400)
            ++m_errors;
    }
    emit requestRecorded(status);
}

void ServerRuntime::resetCounters()
{
    QMutexLocker locker(&runtimeMutex());
    m_requests = 0;
    m_errors = 0;
}

void ServerRuntime::setPaths(const QString &webRoot, const QString &dbPath,
                             const QString &logDir)
{
    QMutexLocker locker(&runtimeMutex());
    m_webRoot = webRoot;
    m_dbPath = dbPath;
    m_logDir = logDir;
}

void ServerRuntime::setVersion(const QString &version)
{
    QMutexLocker locker(&runtimeMutex());
    m_version = version;
}

} // namespace ov
