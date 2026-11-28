#include "static_files.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QStringList>

namespace {

/// 源码中的中文一律用 UTF-8 字面量经 u8"" 传入，避免不同编译器/代码页下的乱码。
QString utf8Text(const char *text)
{
    return QString::fromUtf8(text);
}

QString mimeTypeForPath(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    static const QHash<QString, QString> kMimeTypes = {
        {QStringLiteral("html"), QStringLiteral("text/html; charset=utf-8")},
        {QStringLiteral("htm"), QStringLiteral("text/html; charset=utf-8")},
        {QStringLiteral("css"), QStringLiteral("text/css; charset=utf-8")},
        {QStringLiteral("js"), QStringLiteral("text/javascript; charset=utf-8")},
        {QStringLiteral("mjs"), QStringLiteral("text/javascript; charset=utf-8")},
        {QStringLiteral("json"), QStringLiteral("application/json; charset=utf-8")},
        {QStringLiteral("map"), QStringLiteral("application/json; charset=utf-8")},
        {QStringLiteral("png"), QStringLiteral("image/png")},
        {QStringLiteral("jpg"), QStringLiteral("image/jpeg")},
        {QStringLiteral("jpeg"), QStringLiteral("image/jpeg")},
        {QStringLiteral("gif"), QStringLiteral("image/gif")},
        {QStringLiteral("webp"), QStringLiteral("image/webp")},
        {QStringLiteral("svg"), QStringLiteral("image/svg+xml")},
        {QStringLiteral("ico"), QStringLiteral("image/x-icon")},
        {QStringLiteral("csv"), QStringLiteral("text/csv; charset=utf-8")},
        {QStringLiteral("woff2"), QStringLiteral("font/woff2")},
        {QStringLiteral("woff"), QStringLiteral("font/woff")},
        {QStringLiteral("ttf"), QStringLiteral("font/ttf")},
        {QStringLiteral("txt"), QStringLiteral("text/plain; charset=utf-8")},
        {QStringLiteral("md"), QStringLiteral("text/markdown; charset=utf-8")},
    };
    return kMimeTypes.value(suffix, QStringLiteral("application/octet-stream"));
}

ov::HttpResponse plainTextPage(int status, const char *text)
{
    return ov::HttpResponse::text(status, utf8Text(text));
}

ov::HttpResponse notFoundPage()
{
    return plainTextPage(404, u8"404 Not Found\n请求的资源不存在。\n");
}

ov::HttpResponse forbiddenPage()
{
    return plainTextPage(403, u8"403 Forbidden\n禁止访问该路径。\n");
}

ov::HttpResponse methodNotAllowedPage()
{
    ov::HttpResponse response = plainTextPage(405, u8"405 Method Not Allowed\n静态资源只支持 GET 与 HEAD。\n");
    response.setHeader(QStringLiteral("Allow"), QStringLiteral("GET, HEAD"));
    return response;
}

ov::HttpResponse internalErrorPage()
{
    return plainTextPage(500, u8"500 Internal Server Error\n读取文件失败。\n");
}

/// 是否含有 ".." 路径段（解码之后的判定，防目录穿越）。
bool containsParentSegment(const QString &path)
{
    const QStringList segments = path.split(QLatin1Char('/'));
    for (const QString &segment : segments) {
        if (segment == QLatin1String(".."))
            return true;
    }
    return false;
}

/// 相对路径是否向上逃逸（Qt 路径统一使用 '/' 分隔）。
bool escapesRoot(const QString &relative)
{
    return relative == QLatin1String("..")
        || relative.startsWith(QLatin1String("../"));
}

} // namespace

namespace ov {

StaticFileServer::StaticFileServer(const QString &rootDir, const QString &defaultPage)
    : m_rootDir(QDir(rootDir).absolutePath())
    , m_defaultPage(defaultPage.isEmpty() ? QStringLiteral("login.html") : defaultPage)
{
    while (m_defaultPage.startsWith(QLatin1Char('/')))
        m_defaultPage.remove(0, 1);
}

bool StaticFileServer::serve(const HttpRequest &request, HttpResponse *response) const
{
    if (!response)
        return false;

    const QString method = request.method.toUpper();
    const QString &path = request.path;

    // /api 开头的路径属于 API 命名空间：不当作静态资源，交回 HttpServer 决定 404/405。
    if (path == QLatin1String("/api") || path.startsWith(QLatin1String("/api/")))
        return false;

    // 静态资源只接受 GET / HEAD，其余方法 405（HEAD 与 GET 同一套逻辑，由 HttpServer 丢弃 body）。
    if (method != QLatin1String("GET") && method != QLatin1String("HEAD")) {
        *response = methodNotAllowedPage();
        return true;
    }

    // 基础合法性：必须以 '/' 开头；反斜杠、NUL、任何 ".." 段一律拒绝。
    if (path.isEmpty()
        || !path.startsWith(QLatin1Char('/'))
        || path.contains(QLatin1Char('\\'))
        || path.contains(QChar(QChar::Null))
        || containsParentSegment(path)) {
        *response = forbiddenPage();
        return true;
    }

    // 规范化：处理 "."、重复斜杠、结尾斜杠等。
    const QString cleaned = QDir::cleanPath(path);
    const QDir root(m_rootDir);

    if (cleaned == QLatin1String("/") || cleaned == QLatin1String(".")) {
        // 根路径统一跳登录页（相对 Location，避免泄露监听地址）。
        *response = HttpResponse::redirect(302, QLatin1Char('/') + m_defaultPage);
        return true;
    }

    QString relative = cleaned;
    while (relative.startsWith(QLatin1Char('/')))
        relative.remove(0, 1);

    if (relative.isEmpty()
        || relative == QLatin1String(".")
        || escapesRoot(relative)
        || QDir::isAbsolutePath(relative)
        || (relative.size() >= 2 && relative.at(1) == QLatin1Char(':'))) {
        *response = forbiddenPage();
        return true;
    }

    // 拼到根目录后再次用 relativeFilePath 判定是否逃逸（Windows 盘符/大小写一并覆盖）。
    const QString candidate = root.absoluteFilePath(relative);
    const QString rootRelative = root.relativeFilePath(candidate);
    if (escapesRoot(rootRelative) || QDir::isAbsolutePath(rootRelative)) {
        *response = forbiddenPage();
        return true;
    }

    const QFileInfo info(candidate);
    if (info.isDir()) {
        // 不提供目录列表（根路径已在上面处理）。
        *response = notFoundPage();
        return true;
    }
    if (!info.exists() || !info.isFile()) {
        *response = notFoundPage();
        return true;
    }

    // 解析符号链接后再确认一次没有逃出根目录。
    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty()) {
        *response = notFoundPage();
        return true;
    }
    const QString canonicalRelative = root.relativeFilePath(canonical);
    if (escapesRoot(canonicalRelative) || QDir::isAbsolutePath(canonicalRelative)) {
        *response = forbiddenPage();
        return true;
    }

    QFile file(canonical);
    if (!file.open(QIODevice::ReadOnly)) {
        *response = internalErrorPage();
        return true;
    }
    const QByteArray data = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        *response = internalErrorPage();
        return true;
    }

    *response = ov::HttpResponse();
    response->status = 200;
    response->setHeader(QStringLiteral("Content-Type"), mimeTypeForPath(cleaned));
    response->setHeader(QStringLiteral("Cache-Control"), QStringLiteral("no-store"));
    response->body = data;
    return true;
}

} // namespace ov
