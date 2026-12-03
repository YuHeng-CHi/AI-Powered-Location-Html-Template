// ============================================================
// http/http_server.h
// 职责：HTTP 协议层：连接、报文解析、限流、静态文件、响应渲染
// 约定：本层只做协议与限流，不承载业务规则
// ============================================================
#pragma once

#include "http_types.h"
#include "router.h"
#include "static_files.h"

#include <QObject>
#include <QString>
#include <QStringList>

class QTcpServer;
class QTcpSocket;

namespace ov {

/// 极简 HTTP/1.1 服务器（Qt 本环境未提供 QHttpServer 模块，故基于 QTcpServer 手写）。
/// 约定：一个连接处理一个请求后关闭（响应带 Connection: close）；API 路由优先，未命中再走静态文件。
class HttpServer : public QObject {
    Q_OBJECT
public:
    HttpServer(Router *router, StaticFileServer *staticFiles, QObject *parent = nullptr);
    ~HttpServer() override;

    /// host 支持 "0.0.0.0" / "127.0.0.1" / "::" 等；port 为 0 时由系统分配。
    bool listen(const QString &host, quint16 port, QString *errorMessage = nullptr);
    quint16 port() const;
    bool isListening() const;

    /// 请求体上限（超过返回 413），默认 1 MiB。
    void setMaxBodyBytes(qint64 bytes);

    /// 可信反向代理列表（IP 或 IPv4 CIDR）。只有来自这些地址的请求才采信
    /// X-Forwarded-For / X-Real-IP；默认信任本机回环（隧道客户端在本机）。
    void setTrustedProxies(const QStringList &proxies);

private slots:
    void onNewConnection();

private:
    void handleConnection(QTcpSocket *socket);

    Router *m_router = nullptr;
    StaticFileServer *m_staticFiles = nullptr;
    QTcpServer *m_server = nullptr;
    qint64 m_maxBodyBytes = 1024 * 1024;
    QStringList m_trustedProxies{QStringLiteral("127.0.0.1"), QStringLiteral("::1")};
};

} // namespace ov
