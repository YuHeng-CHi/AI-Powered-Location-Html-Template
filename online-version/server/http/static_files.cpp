// ============================================================
// http/static_files.cpp
// 职责：静态文件服务：路径安全检查、MIME、审核模式白名单
// 约定：本层只做协议与限流，不承载业务规则
// ============================================================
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

/// 文本类资源才值得压缩（WebP/JPEG/PNG 已经是压缩格式）。
bool isCompressible(const QString &path)
{
    static const QStringList suffixes = {
        QStringLiteral("html"), QStringLiteral("htm"), QStringLiteral("css"),
        QStringLiteral("js"), QStringLiteral("mjs"), QStringLiteral("json"),
        QStringLiteral("svg"), QStringLiteral("txt"), QStringLiteral("md"),
    };
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

/// 只有"内容不会变"的资源才允许长缓存：图片、字体。
/// HTML / CSS / JS 绝不能长缓存——改完样式用户看不到，
/// 只能靠 Ctrl+F5 才发现，这正是踩过的坑。
bool isImmutableAsset(const QString &path)
{
    static const QStringList suffixes = {
        QStringLiteral("png"),  QStringLiteral("jpg"),  QStringLiteral("jpeg"),
        QStringLiteral("webp"), QStringLiteral("gif"),  QStringLiteral("ico"),
        QStringLiteral("svg"),  QStringLiteral("woff"), QStringLiteral("woff2"),
        QStringLiteral("ttf"),
    };
    return suffixes.contains(QFileInfo(path).suffix().toLower());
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

StaticFileServer::StaticFileServer(const QString &rootDir, const QString &defaultPage,
                                SiteMode mode)
    : m_rootDir(QDir(rootDir).absolutePath())
    , m_defaultPage(defaultPage.isEmpty() ? QStringLiteral("login.html") : defaultPage)
    , m_mode(mode)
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
        // 审核模式：根路径进个人空间；正常模式：进登录页。
        // 都用相对 Location，避免泄露监听地址。
        const QString target = m_mode == SiteMode::Review ? QStringLiteral("space/")
                                                          : m_defaultPage;
        *response = HttpResponse::redirect(302, QLatin1Char('/') + target);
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

    // 审核模式白名单：只放行 /space/ 下的内容。
    // 登录页、后台页、前端脚本与业务图片全部 404——这是"绝对不出现注册信息"的硬保证，
    // 不依赖"页面上没有链接"，而是根本取不到文件。
    if (m_mode == SiteMode::Review
        && relative != QLatin1String("space")
        && !relative.startsWith(QLatin1String("space/"))) {
        *response = notFoundPage();
        return true;
    }

    // 拼到根目录后再次用 relativeFilePath 判定是否逃逸（Windows 盘符/大小写一并覆盖）。
    const QString candidate = root.absoluteFilePath(relative);
    const QString rootRelative = root.relativeFilePath(candidate);
    if (escapesRoot(rootRelative) || QDir::isAbsolutePath(rootRelative)) {
        *response = forbiddenPage();
        return true;
    }

    // 目录：只认目录下的 index.html，绝不列目录。
    QString filePath = candidate;
    QFileInfo info(filePath);
    if (info.isDir()) {
        const QString indexCandidate =
            QDir(filePath).absoluteFilePath(QStringLiteral("index.html"));
        const QFileInfo indexInfo(indexCandidate);
        if (!indexInfo.exists() || !indexInfo.isFile()) {
            *response = notFoundPage();
            return true;
        }
        filePath = indexCandidate;
        info = QFileInfo(filePath);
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
    response->setHeader(QStringLiteral("Content-Type"), mimeTypeForPath(filePath));
    // 图片/字体长缓存；其余（HTML/CSS/JS）每次协商，命中 ETag 走 304 也很便宜
    response->setHeader(QStringLiteral("Cache-Control"),
                        isImmutableAsset(filePath)
                            ? QStringLiteral("public, max-age=604800")
                            : QStringLiteral("no-cache"));

    // ETag = 大小 + 修改时间：再次访问命中即 304，省掉整包传输。
    const QString etag = QStringLiteral("\"%1-%2\"")
                             .arg(info.size())
                             .arg(info.lastModified().toSecsSinceEpoch());
    response->setHeader(QStringLiteral("ETag"), etag);

    const QString ifNoneMatch = request.header(QStringLiteral("if-none-match"));
    if (!ifNoneMatch.isEmpty() && ifNoneMatch == etag) {
        response->status = 304;
        response->body.clear();
        return true;
    }

    // 文本资源做 deflate（图片/字体已经是压缩格式，再压只是浪费 CPU）。
    const QString acceptEncoding = request.header(QStringLiteral("accept-encoding")).toLower();
    if (isCompressible(filePath) && data.size() > 1024
        && acceptEncoding.contains(QLatin1String("deflate"))) {
        const QByteArray compressed = qCompress(data, 6).mid(4); // 去掉 4 字节自带头
        if (compressed.size() < data.size()) {
            response->body = compressed;
            response->setHeader(QStringLiteral("Content-Encoding"), QStringLiteral("deflate"));
            response->setHeader(QStringLiteral("Vary"), QStringLiteral("Accept-Encoding"));
            return true;
        }
    }

    response->body = data;
    return true;
}

} // namespace ov
