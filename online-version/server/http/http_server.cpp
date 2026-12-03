// ============================================================
// http/http_server.cpp
// 职责：HTTP 服务器：连接生命周期、报文解析、全局限流、路由分发、响应写回
// 约定：本层只做协议与限流，不承载业务规则
// ============================================================
#include "http/client_address.h"
#include "http/rate_limiter.h"
#include "http_server.h"

#include "core/runtime.h"

#include <QAbstractSocket>
#include <QByteArray>
#include <QDateTime>
#include <QDebug>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QList>
#include <QLocale>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QtGlobal>

namespace {

/// 全局限流器：单机部署足够，多实例部署时每个实例各自计数
ov::RateLimiter &globalRateLimiter()
{
    static ov::RateLimiter limiter;
    return limiter;
}

/// 按接口类别选择限流策略：不同路径用不同额度
struct RateRule
{
    int limit;
    int windowSec;
};

RateRule rateRuleFor(const QString &path)
{
    // 登录/注册：防爆破（10 次/分钟/IP）
    if (path.startsWith(QStringLiteral("/api/auth/")))
        return {10, 60};
    // WPS 推送：表单系统可能短时推送多条，但也要防刷（300 次/分钟/IP）
    if (path.startsWith(QStringLiteral("/api/integrations/wps/webhook")))
        return {300, 60};
    // 其它业务接口：300 次/分钟/IP
    if (path.startsWith(QStringLiteral("/api/")))
        return {300, 60};
    // 静态资源：1200 次/分钟/IP（防止被当 CDN 刷流量）
    return {1200, 60};
}

} // namespace


namespace {

constexpr qsizetype kMaxHeaderBytes = 64 * 1024;
constexpr qsizetype kMaxPathBytes = 16 * 1024;
constexpr qsizetype kMaxHeaderCount = 256;
constexpr int kReadTimeoutMs = 15000;
constexpr int kWriteTimeoutMs = 10000;

/// 源码中的中文一律以 UTF-8 字面量（u8 前缀）传入，避免不同代码页下的乱码。
QString utf8Text(const char *text)
{
    return QString::fromUtf8(text);
}

const char *reasonPhrase(int status)
{
    switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 206: return "Partial Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 303: return "See Other";
    case 304: return "Not Modified";
    case 307: return "Temporary Redirect";
    case 308: return "Permanent Redirect";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 414: return "URI Too Long";
    case 415: return "Unsupported Media Type";
    case 417: return "Expectation Failed";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    default: return "Unknown";
    }
}

/// RFC 9110 tchar：!#$%&'*+-.^_|~ 等符号 / DIGIT / ALPHA
bool isTokenChar(char c)
{
    const unsigned char uc = static_cast<unsigned char>(c);
    if ((uc >= '0' && uc <= '9') || (uc >= 'A' && uc <= 'Z') || (uc >= 'a' && uc <= 'z'))
        return true;
    switch (uc) {
    case '!':
    case '#':
    case '$':
    case '%':
    case '&':
    case '\'':
    case '*':
    case '+':
    case '-':
    case '.':
    case '^':
    case '_':
    case '|':
    case '~':
        return true;
    default:
        return false;
    }
}

int hexDigit(char c)
{
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc >= '0' && uc <= '9')
        return uc - '0';
    if (uc >= 'a' && uc <= 'f')
        return uc - 'a' + 10;
    if (uc >= 'A' && uc <= 'F')
        return uc - 'A' + 10;
    return -1;
}

/// 百分号解码：非法 %XX 返回 false（调用方回 400）。plusAsSpace 用于查询串（'+' → 空格）。
bool decodeComponent(const QByteArray &raw, bool plusAsSpace, QString *decoded)
{
    if (!decoded)
        return false;
    QByteArray bytes;
    bytes.reserve(raw.size());
    for (qsizetype i = 0; i < raw.size(); ++i) {
        const char c = raw.at(i);
        if (c == '%') {
            if (i + 2 >= raw.size())
                return false;
            const int high = hexDigit(raw.at(i + 1));
            const int low = hexDigit(raw.at(i + 2));
            if (high < 0 || low < 0)
                return false;
            bytes.append(static_cast<char>((high << 4) | low));
            i += 2;
        } else if (plusAsSpace && c == '+') {
            bytes.append(' ');
        } else {
            bytes.append(c);
        }
    }
    *decoded = QString::fromUtf8(bytes);
    return true;
}

bool parseQueryString(const QByteArray &rawQuery, QHash<QString, QString> *query)
{
    if (!query)
        return false;
    const QList<QByteArray> parts = rawQuery.split('&');
    for (const QByteArray &part : parts) {
        if (part.isEmpty())
            continue;
        const qsizetype equals = part.indexOf('=');
        const QByteArray rawKey = equals < 0 ? part : part.left(equals);
        const QByteArray rawValue = equals < 0 ? QByteArray() : part.mid(equals + 1);
        QString key;
        QString value;
        if (!decodeComponent(rawKey, true, &key) || !decodeComponent(rawValue, true, &value))
            return false;
        if (!key.isEmpty() && !query->contains(key))
            query->insert(key, value);
    }
    return true;
}

struct ParseError {
    int status = 400;
    QString code = QStringLiteral("bad_request");
    QString message = QStringLiteral("Bad Request");
};

bool parseTarget(QByteArray target, ov::HttpRequest *request)
{
    if (target == "*") {
        // 只允许 OPTIONS *（服务器级预检）。
        if (request->method != QLatin1String("OPTIONS"))
            return false;
        request->path = QStringLiteral("*");
        return true;
    }

    // absolute-form（代理风格）转 origin-form：http://host/path → /path
    if (target.startsWith("http://") || target.startsWith("https://")) {
        const qsizetype schemeEnd = target.indexOf("://");
        if (schemeEnd < 0)
            return false;
        const qsizetype pathStart = target.indexOf('/', schemeEnd + 3);
        target = pathStart < 0 ? QByteArrayLiteral("/") : target.mid(pathStart);
    }

    const qsizetype fragment = target.indexOf('#');
    if (fragment >= 0)
        target = target.left(fragment);

    const qsizetype questionMark = target.indexOf('?');
    const QByteArray rawPath = questionMark < 0 ? target : target.left(questionMark);
    const QByteArray rawQuery = questionMark < 0 ? QByteArray() : target.mid(questionMark + 1);

    if (rawPath.isEmpty() || !rawPath.startsWith('/'))
        return false;
    if (rawPath.size() > kMaxPathBytes)
        return false;

    QString path;
    if (!decodeComponent(rawPath, false, &path))
        return false;
    if (path.isEmpty() || !path.startsWith(QLatin1Char('/')))
        return false;
    // 解码后不允许出现 NUL 字节（%00），避免底层文件 API 截断路径。
    if (path.contains(QChar(QChar::Null)))
        return false;

    request->path = path;
    return parseQueryString(rawQuery, &request->query);
}

bool parseRequestLine(const QByteArray &line, ov::HttpRequest *request)
{
    const qsizetype firstSpace = line.indexOf(' ');
    if (firstSpace <= 0)
        return false;
    const qsizetype secondSpace = line.indexOf(' ', firstSpace + 1);
    if (secondSpace <= firstSpace + 1)
        return false;

    const QByteArray method = line.left(firstSpace);
    const QByteArray target = line.mid(firstSpace + 1, secondSpace - firstSpace - 1);
    const QByteArray version = line.mid(secondSpace + 1);

    for (const char c : method) {
        if (!isTokenChar(c))
            return false;
    }
    // 仅接受 HTTP/1.0 与 HTTP/1.1（其他协议版本回 400，避免误判为可处理请求）。
    if (version != "HTTP/1.0" && version != "HTTP/1.1")
        return false;

    request->method = QString::fromLatin1(method).toUpper();
    if (request->method.isEmpty())
        return false;
    return parseTarget(target, request);
}

bool parseHeaderLines(const QList<QByteArray> &lines, qsizetype startIndex,
                      ov::HttpRequest *request, qint64 *contentLength)
{
    bool hasContentLength = false;
    for (qsizetype i = startIndex + 1; i < lines.size(); ++i) {
        const QByteArray &line = lines.at(i);
        if (line.isEmpty())
            continue;
        if (line.startsWith(' ') || line.startsWith('\t'))
            return false; // 不支持 obs-fold 折行头
        const qsizetype colon = line.indexOf(':');
        if (colon <= 0)
            return false;

        const QByteArray rawName = line.left(colon);
        for (const char c : rawName) {
            if (!isTokenChar(c))
                return false;
        }

        const QByteArray rawValue = line.mid(colon + 1);
        for (const char c : rawValue) {
            const unsigned char uc = static_cast<unsigned char>(c);
            if ((uc < 0x20 && c != '\t') || uc == 0x7f)
                return false; // 头部值不允许控制字符
        }

        const QString name = QString::fromLatin1(rawName).toLower();
        const QString value = QString::fromUtf8(rawValue).trimmed();

        if (name == QLatin1String("content-length")) {
            if (value.isEmpty())
                return false;
            for (const QChar ch : value) {
                if (ch < QLatin1Char('0') || ch > QLatin1Char('9'))
                    return false;
            }
            bool ok = false;
            const qint64 parsed = value.toLongLong(&ok);
            if (!ok || parsed < 0)
                return false;
            if (hasContentLength && *contentLength != parsed)
                return false; // 冲突的 Content-Length 视为请求走私风险
            *contentLength = parsed;
            hasContentLength = true;
        }

        request->headers.insert(name, value);
    }
    return true;
}

bool parseRequestHead(const QByteArray &headerBlock, ov::HttpRequest *request,
                      qint64 *contentLength, ParseError *error)
{
    QList<QByteArray> lines = headerBlock.split('\n');
    for (QByteArray &line : lines) {
        if (line.endsWith('\r'))
            line.chop(1);
    }

    qsizetype start = 0;
    while (start < lines.size() && lines.at(start).isEmpty())
        ++start; // 容忍请求行前的空行
    if (start >= lines.size()) {
        error->message = utf8Text(u8"缺少 HTTP 请求行");
        return false;
    }
    if (lines.size() - start > kMaxHeaderCount) {
        error->message = utf8Text(u8"请求头数量过多");
        return false;
    }
    if (!parseRequestLine(lines.at(start), request)) {
        error->message = utf8Text(u8"HTTP 请求行格式不正确");
        return false;
    }
    if (!parseHeaderLines(lines, start, request, contentLength)) {
        error->message = utf8Text(u8"HTTP 请求头格式不正确");
        return false;
    }
    if (request->headers.contains(QStringLiteral("transfer-encoding"))) {
        error->message = utf8Text(u8"不支持分块传输编码");
        return false;
    }
    return true;
}

QString httpDate()
{
    static const QString kFormat = QStringLiteral("ddd, dd MMM yyyy HH:mm:ss 'GMT'");
    return QLocale::c().toString(QDateTime::currentDateTimeUtc(), kFormat);
}

QString peerAddressOf(const QTcpSocket *socket)
{
    if (!socket)
        return QStringLiteral("-");
    const QHostAddress address = socket->peerAddress();
    if (address.isNull())
        return QStringLiteral("-");
    bool isIpv4 = false;
    const quint32 ipv4 = address.toIPv4Address(&isIpv4);
    if (isIpv4)
        return QHostAddress(ipv4).toString();
    return address.toString();
}

QString notFoundPageHtml()
{
    return utf8Text(u8"<!DOCTYPE html>\n"
                    u8"<html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
                    u8"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
                    u8"<title>404 · 页面不存在</title></head>"
                    u8"<body style=\"font-family:system-ui,sans-serif;text-align:center;padding:64px 16px\">"
                    u8"<h1>404</h1><p>请求的页面不存在。</p>"
                    u8"<p><a href=\"/\">返回登录页</a></p></body></html>\n");
}

/// 统一渲染 HTTP/1.1 响应字节流：状态行 + 业务头 + 安全头 + Content-Length + body。
/// HEAD 请求保留 Content-Length（与 GET 一致），但不写 body。
QByteArray buildResponseBytes(const ov::HttpRequest &request, const ov::HttpResponse &response)
{
    const int status = response.status;
    const bool canHaveBody = status != 204 && status != 304;

    QByteArray out;
    out.reserve(response.body.size() + 512);

    out += "HTTP/1.1 ";
    out += QByteArray::number(status);
    out += ' ';
    out += reasonPhrase(status);
    out += "\r\n";

    bool hasContentType = false;
    bool hasCacheControl = false;
    for (const QPair<QString, QString> &pair : response.headers) {
        const QString &name = pair.first;
        const QString &value = pair.second;
        // 防响应头注入：任何含 CR/LF 的字段直接丢弃。
        if (name.contains(QLatin1Char('\r')) || name.contains(QLatin1Char('\n'))
            || value.contains(QLatin1Char('\r')) || value.contains(QLatin1Char('\n'))) {
            continue;
        }
        // 以下头由本函数统一输出（Content-Length 一律按实际 body 计算，避免走私/截断）。
        if (name.compare(QLatin1String("content-length"), Qt::CaseInsensitive) == 0
            || name.compare(QLatin1String("connection"), Qt::CaseInsensitive) == 0
            || name.compare(QLatin1String("server"), Qt::CaseInsensitive) == 0
            || name.compare(QLatin1String("date"), Qt::CaseInsensitive) == 0) {
            continue;
        }
        if (name.compare(QLatin1String("content-type"), Qt::CaseInsensitive) == 0)
            hasContentType = true;
        if (name.compare(QLatin1String("cache-control"), Qt::CaseInsensitive) == 0)
            hasCacheControl = true;

        out += name.toUtf8();
        out += ": ";
        out += value.toUtf8();
        out += "\r\n";
    }

    if (!hasCacheControl)
        out += "Cache-Control: no-store\r\n";
    if (!hasContentType && canHaveBody && !response.body.isEmpty())
        out += "Content-Type: text/html; charset=utf-8\r\n";

    out += "Server: class-checkin-online/1.0.0\r\n";
    out += "Date: ";
    out += httpDate().toLatin1();
    out += "\r\n";
    out += "Connection: close\r\n";
    out += "X-Content-Type-Options: nosniff\r\n";
    out += "X-Frame-Options: DENY\r\n";
    out += "Referrer-Policy: no-referrer\r\n";
    // CSP：脚本只允许同源文件（页面里已无内联脚本/内联事件）；
    // 样式保留 unsafe-inline（页面大量使用 style 属性与内联 <style>）。
    out += "Content-Security-Policy: default-src 'self'; script-src 'self'; "
           "style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; "
           "font-src 'self' data:; connect-src 'self'; form-action 'self'; "
           "frame-ancestors 'none'; base-uri 'self'\r\n";
    if (canHaveBody) {
        out += "Content-Length: ";
        out += QByteArray::number(static_cast<qlonglong>(response.body.size()));
        out += "\r\n";
    }
    out += "\r\n";

    if (canHaveBody && request.method != QLatin1String("HEAD"))
        out += response.body;
    return out;
}

/// 单连接状态机：读取 → 解析 → 生成响应 → 写回并关闭（Connection: close）。
/// 不使用 Q_OBJECT，避免 .cpp 内 moc；信号通过成员函数指针连接。
class HttpConnection final : public QObject {
public:
    HttpConnection(QTcpSocket *socket, ov::Router *router, ov::StaticFileServer *staticFiles,
                   qint64 maxBodyBytes, const QStringList &trustedProxies, QObject *parent)
        : QObject(parent)
        , m_socket(socket)
        , m_router(router)
        , m_staticFiles(staticFiles)
        , m_maxBodyBytes(qMax<qint64>(1, maxBodyBytes))
        , m_trustedProxies(trustedProxies)
    {
        m_elapsed.start();
        m_readTimer.setSingleShot(true);
        m_readTimer.setInterval(kReadTimeoutMs);
        connect(&m_readTimer, &QTimer::timeout, this, &HttpConnection::onReadTimeout);

        if (m_socket) {
            connect(m_socket, &QTcpSocket::readyRead, this, &HttpConnection::onReadyRead);
            connect(m_socket, &QTcpSocket::disconnected, this, &HttpConnection::onSocketClosed);
            connect(m_socket, &QTcpSocket::errorOccurred, this, &HttpConnection::onSocketError);
            m_readTimer.start();
            if (m_socket->bytesAvailable() > 0)
                QTimer::singleShot(0, this, &HttpConnection::onReadyRead);
        }
    }

    ~HttpConnection() override = default;

private:
    void onReadyRead()
    {
        if (m_responseSent || !m_socket)
            return;
        m_readTimer.start();

        const QByteArray chunk = m_socket->readAll();
        if (!chunk.isEmpty())
            m_buffer.append(chunk);

        if (!m_headersParsed) {
            qsizetype headerEnd = m_buffer.indexOf("\r\n\r\n");
            qsizetype separatorLength = 4;
            if (headerEnd < 0) {
                headerEnd = m_buffer.indexOf("\n\n");
                separatorLength = 2;
            }
            if (headerEnd < 0) {
                if (m_buffer.size() > kMaxHeaderBytes)
                    fail(400, QStringLiteral("bad_request"), utf8Text(u8"请求头过大"));
                return;
            }

            m_headerLength = headerEnd + separatorLength;
            const QByteArray headerBlock = m_buffer.left(headerEnd);

            ParseError error;
            qint64 contentLength = 0;
            if (!parseRequestHead(headerBlock, &m_request, &contentLength, &error)) {
                fail(error.status, error.code, error.message);
                return;
            }
            m_contentLength = contentLength;
            m_headersParsed = true;
            // 记录客户端 IP：限流审计与 token 记录使用（HTTP 层负责填充，API 层不直接依赖 socket）
            m_request.peerAddress = peerAddressOf(m_socket);
            if (m_request.peerAddress == QLatin1String("-"))
                m_request.peerAddress.clear();

            if (contentLength > m_maxBodyBytes) {
                fail(413, QStringLiteral("payload_too_large"), utf8Text(u8"请求体超过 1 MiB 上限"));
                return;
            }
            if (contentLength > 0
                && m_request.header(QStringLiteral("expect")).compare(QLatin1String("100-continue"),
                                                                      Qt::CaseInsensitive) == 0) {
                m_socket->write("HTTP/1.1 100 Continue\r\n\r\n");
            }
        }

        const qint64 expectedSize = m_headerLength + m_contentLength;
        if (static_cast<qint64>(m_buffer.size()) < expectedSize)
            return;

        m_request.body = m_buffer.mid(static_cast<qsizetype>(m_headerLength),
                                      static_cast<qsizetype>(m_contentLength));
        m_buffer.clear();
        processRequest();
    }

    void processRequest()
    {
        m_readTimer.stop();
        ov::HttpResponse response;

        // 0) 审核模式：API 一律关闭（只留 /api/health 供探活）。
        //    为什么必须关：/api/auth/register 本身就是注册接口，页面藏得住，
        //    接口藏不住。桌面控制台直接读数据库，不依赖 HTTP API，因此关掉无副作用。
        if (m_staticFiles && m_staticFiles->mode() == ov::SiteMode::Review
            && (m_request.path == QLatin1String("/api")
                || m_request.path.startsWith(QLatin1String("/api/")))
            && m_request.path != QLatin1String("/api/health")
            // WPS 表单推送需要外网可达；该端点自身用共享令牌鉴权，未配置令牌时返回 501
            && !m_request.path.startsWith(QLatin1String("/api/integrations/wps/webhook"))) {
            sendResponse(ov::HttpResponse::error(404, QStringLiteral("not_found"),
                                                 utf8Text(u8"接口不存在")));
            return;
        }

        // 0.5) 限流：按「来源 IP + 接口类别」滑动窗口，超出直接 429。
        //      隧道（cpolar/ngrok）会在 X-Forwarded-For 里带真实用户 IP，
        //      必须用它做键，否则所有公网用户会共享 127.0.0.1 一个桶。
        //      但转发头只有来自可信代理时才采信（setTrustedProxies）：
        //      直连客户端伪造这个头换不到新的限流身份，键仍是它自己的地址。
        //      本机直连（没有采信转发头）属于开发/控制台流量，不限流，避免自测被误伤。
        {
            const QString peer = m_request.peerAddress.isEmpty()
                                     ? (m_socket ? m_socket->peerAddress().toString() : QStringLiteral("-"))
                                     : m_request.peerAddress;
            bool forwarded = false;
            const QString client = ov::http::clientAddress(
                peer, m_request.header(QStringLiteral("x-forwarded-for")),
                m_request.header(QStringLiteral("x-real-ip")), m_trustedProxies, &forwarded);
            const QString ip = client.isEmpty() ? peer : client;
            const bool loopback = ip == QLatin1String("127.0.0.1")
                                  || ip == QLatin1String("::1")
                                  || ip.startsWith(QLatin1String("::ffff:127."))
                                  || ip.isEmpty() || ip == QLatin1String("-");
            if (loopback && !forwarded) {
                // 本机直连：只记录，不限流（公网流量一定经过可信代理并带转发头）
            } else {
                const RateRule rule = rateRuleFor(m_request.path);
                int retryAfter = 1;
                const QString bucket = m_request.path.startsWith(QStringLiteral("/api/auth/"))
                                           ? QStringLiteral("auth")
                                           : m_request.path.startsWith(QStringLiteral("/api/"))
                                                 ? QStringLiteral("api")
                                                 : QStringLiteral("static");
                if (!globalRateLimiter().allow(ip + QLatin1Char('|') + bucket, rule.limit,
                                               rule.windowSec, &retryAfter)) {
                    response = ov::HttpResponse::error(
                        429, QStringLiteral("rate_limited"),
                        utf8Text(u8"请求过于频繁，请稍后再试"));
                    response.setHeader(QStringLiteral("Retry-After"), QString::number(retryAfter));
                    sendResponse(response);
                    return;
                }
            }
        }

        // 1) 路由优先（Router 内部已处理 HEAD → GET 的匹配）。
        if (m_router && m_router->dispatch(m_request, &response)) {
            sendResponse(response);
            return;
        }

        // 2) 预检请求：统一 204 + Allow，不进入静态文件逻辑。
        if (m_request.method == QLatin1String("OPTIONS")) {
            response = ov::HttpResponse();
            response.status = 204;
            response.setHeader(QStringLiteral("Allow"), QStringLiteral("GET, HEAD, POST, PUT, DELETE, OPTIONS"));
            sendResponse(response);
            return;
        }

        // 3) 静态文件回退。
        if (m_staticFiles && m_staticFiles->serve(m_request, &response)) {
            sendResponse(response);
            return;
        }

        // 4) 路径已注册但方法不匹配 → 405 JSON。
        if (m_router && m_router->hasPath(m_request.path)) {
            response = ov::HttpResponse::error(405, QStringLiteral("method_not_allowed"),
                                               utf8Text(u8"该接口不支持此请求方法"));
            response.setHeader(QStringLiteral("Allow"), QStringLiteral("GET, HEAD, POST, PUT, DELETE, OPTIONS"));
            sendResponse(response);
            return;
        }

        // 5) /api/ 下未注册的接口 → 404 JSON。
        if (m_request.path.startsWith(QLatin1String("/api/"))
            || m_request.path == QLatin1String("/api")) {
            sendResponse(ov::HttpResponse::error(404, QStringLiteral("not_found"),
                                                 utf8Text(u8"接口不存在")));
            return;
        }

        // 6) 其余交给静态 404 页。
        sendResponse(ov::HttpResponse::text(404, notFoundPageHtml(),
                                            QStringLiteral("text/html; charset=utf-8")));
    }

    void fail(int status, const QString &code, const QString &message)
    {
        sendResponse(ov::HttpResponse::error(status, code, message));
    }

    void sendResponse(const ov::HttpResponse &response)
    {
        if (m_responseSent)
            return;
        m_responseSent = true;
        m_readTimer.stop();

        logAccess(response.status, m_elapsed.elapsed());

        if (!m_socket)
            return;

        // 丢弃未消费的入站数据，降低关闭时因接收缓冲非空触发 RST 的概率。
        if (m_socket->bytesAvailable() > 0)
            m_socket->readAll();

        const QByteArray payload = buildResponseBytes(m_request, response);
        if (m_socket->write(payload) < 0) {
            discardAndClose();
            return;
        }
        m_socket->flush();
        m_socket->disconnectFromHost();

        // 写超时兜底：对端不读取时强制释放 socket。
        QTcpSocket *socket = m_socket.data();
        QTimer::singleShot(kWriteTimeoutMs, socket, [socket]() {
            if (socket->state() != QAbstractSocket::UnconnectedState)
                socket->abort();
        });
    }

    void logAccess(int status, qint64 elapsedMs) const
    {
        const QString method = m_request.method.isEmpty() ? QStringLiteral("-") : m_request.method;
        // 只记录路径，不记录查询串/请求头/请求体（避免泄露 token、密码等敏感信息）。
        const QString path = m_request.path.isEmpty() ? QStringLiteral("-") : m_request.path;
        const QString ip = peerAddressOf(m_socket);
        qInfo().noquote() << QStringLiteral("%1 %2 %3 -> %4 (%5 ms)")
                                 .arg(ip, method, path)
                                 .arg(QString::number(status), QString::number(elapsedMs));
        ov::ServerRuntime::instance().recordRequest(status);
    }

    void onSocketClosed()
    {
        m_readTimer.stop();
        if (m_socket)
            m_socket->deleteLater();
        deleteLater();
    }

    void onSocketError(QAbstractSocket::SocketError error)
    {
        if (error == QAbstractSocket::RemoteHostClosedError)
            return;
        discardAndClose();
    }

    void onReadTimeout()
    {
        if (m_responseSent)
            return;
        discardAndClose();
    }

    void discardAndClose()
    {
        m_readTimer.stop();
        m_responseSent = true;
        if (m_socket) {
            m_socket->abort();
            m_socket->deleteLater();
        }
        deleteLater();
    }

    QPointer<QTcpSocket> m_socket;
    ov::Router *m_router = nullptr;
    ov::StaticFileServer *m_staticFiles = nullptr;
    qint64 m_maxBodyBytes = 1024 * 1024;
    /// 可信反向代理：只有来自这些地址的请求才采信转发头
    QStringList m_trustedProxies;
    QByteArray m_buffer;
    ov::HttpRequest m_request;
    qint64 m_headerLength = 0;
    qint64 m_contentLength = 0;
    bool m_headersParsed = false;
    bool m_responseSent = false;
    QElapsedTimer m_elapsed;
    QTimer m_readTimer;
};

} // namespace

namespace ov {
HttpServer::HttpServer(Router *router, StaticFileServer *staticFiles, QObject *parent)
    : QObject(parent)
    , m_router(router)
    , m_staticFiles(staticFiles)
{
    // 限流桶清理：每 5 分钟丢弃 10 分钟没有动静的 IP 桶，避免长期运行内存缓慢增长
    auto *ratePruneTimer = new QTimer(this);
    ratePruneTimer->setInterval(5 * 60 * 1000);
    QObject::connect(ratePruneTimer, &QTimer::timeout, this, []() {
        globalRateLimiter().prune();
    });
    ratePruneTimer->start();
}

HttpServer::~HttpServer()
{
    if (m_server) {
        m_server->close();
        delete m_server;
        m_server = nullptr;
    }
}

bool HttpServer::listen(const QString &host, quint16 port, QString *errorMessage)
{
    if (errorMessage)
        errorMessage->clear();

    if (m_server) {
        m_server->close();
        delete m_server;
        m_server = nullptr;
    }

    m_server = new QTcpServer(this);
    connect(m_server, &QTcpServer::newConnection, this, &HttpServer::onNewConnection);

    const QString trimmed = host.trimmed();
    QHostAddress address;
    if (trimmed.isEmpty() || trimmed == QLatin1String("*")) {
        address = QHostAddress::AnyIPv4;
    } else if (trimmed.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0) {
        address = QHostAddress::LocalHost;
    } else if (!address.setAddress(trimmed)) {
        if (errorMessage)
            *errorMessage = utf8Text(u8"无效的监听地址：") + host;
        return false;
    }

    if (!m_server->listen(address, port)) {
        if (errorMessage)
            *errorMessage = m_server->errorString();
        return false;
    }
    return true;
}

quint16 HttpServer::port() const
{
    return m_server ? m_server->serverPort() : 0;
}

bool HttpServer::isListening() const
{
    return m_server && m_server->isListening();
}

void HttpServer::setTrustedProxies(const QStringList &proxies)
{
    m_trustedProxies = proxies;
    if (m_trustedProxies.isEmpty()) {
        // 空配置 = 不信任任何转发头（直连部署最安全）
        qInfo().noquote() << QStringLiteral("http: 未配置可信代理，转发头一律忽略");
    } else {
        qInfo().noquote()
            << QStringLiteral("http: 可信代理 %1")
                   .arg(m_trustedProxies.join(QStringLiteral(", ")));
    }
}

void HttpServer::setMaxBodyBytes(qint64 bytes)
{
    m_maxBodyBytes = qMax<qint64>(1, bytes);
}

void HttpServer::onNewConnection()
{
    if (!m_server)
        return;
    while (m_server->hasPendingConnections()) {
        QTcpSocket *socket = m_server->nextPendingConnection();
        if (!socket)
            break;
        handleConnection(socket);
    }
}

void HttpServer::handleConnection(QTcpSocket *socket)
{
    if (!socket)
        return;
    socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    new HttpConnection(socket, m_router, m_staticFiles, m_maxBodyBytes, m_trustedProxies, this);
}

} // namespace ov
