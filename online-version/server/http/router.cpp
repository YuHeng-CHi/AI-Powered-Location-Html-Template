// ============================================================
// http/router.cpp
// 职责：HTTP 协议层：连接、报文解析、限流、静态文件、响应渲染
// 约定：本层只做协议与限流，不承载业务规则
// ============================================================
#include "router.h"

namespace {

QString normalizePath(const QString &path)
{
    QString normalized = path.trimmed();
    if (normalized.isEmpty())
        return QStringLiteral("/");
    if (!normalized.startsWith(QLatin1Char('/')))
        normalized.prepend(QLatin1Char('/'));
    while (normalized.size() > 1 && normalized.endsWith(QLatin1Char('/')))
        normalized.chop(1);
    return normalized;
}

bool isParameterSegment(const QString &segment)
{
    return segment.size() > 1 && segment.startsWith(QLatin1Char(':'));
}

} // namespace

namespace ov {

QStringList Router::splitPath(const QString &path)
{
    const QString normalized = normalizePath(path);
    if (normalized == QLatin1String("/"))
        return {};
    return normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts);
}

bool Router::matchPath(const QStringList &patternSegments, const QStringList &pathSegments,
                       QHash<QString, QString> *params)
{
    if (patternSegments.size() != pathSegments.size())
        return false;
    QHash<QString, QString> captured;
    for (qsizetype i = 0; i < patternSegments.size(); ++i) {
        const QString &pattern = patternSegments.at(i);
        const QString &actual = pathSegments.at(i);
        if (isParameterSegment(pattern)) {
            if (actual.isEmpty())
                return false;
            captured.insert(pattern.mid(1), actual);
            continue;
        }
        if (pattern != actual)
            return false;
    }
    if (params)
        *params = captured;
    return true;
}

void Router::add(const QString &method, const QString &path, Handler handler)
{
    Entry entry;
    entry.method = method.toUpper();
    entry.path = normalizePath(path);
    entry.segments = splitPath(entry.path);
    entry.handler = std::move(handler);
    m_routes.append(std::move(entry));
}

bool Router::dispatch(HttpRequest &request, HttpResponse *response) const
{
    if (!response)
        return false;
    const QString method = request.method.toUpper();
    const QString normalizedPath = normalizePath(request.path);
    const QStringList pathSegments = splitPath(normalizedPath);

    // 先扫一遍精确匹配（占绝大多数请求），再退化为参数匹配。
    for (const Entry &entry : m_routes) {
        if (entry.path != normalizedPath)
            continue;
        const bool methodMatches = entry.method == method
            || (method == QLatin1String("HEAD") && entry.method == QLatin1String("GET"));
        if (!methodMatches)
            continue;
        request.pathParams.clear();
        *response = entry.handler(request);
        return true;
    }

    for (const Entry &entry : m_routes) {
        QHash<QString, QString> params;
        if (!matchPath(entry.segments, pathSegments, &params))
            continue;
        const bool methodMatches = entry.method == method
            || (method == QLatin1String("HEAD") && entry.method == QLatin1String("GET"));
        if (!methodMatches)
            continue;
        request.pathParams = params;
        *response = entry.handler(request);
        return true;
    }
    return false;
}

bool Router::hasPath(const QString &path) const
{
    const QString normalizedPath = normalizePath(path);
    const QStringList pathSegments = splitPath(normalizedPath);
    for (const Entry &entry : m_routes) {
        if (entry.path == normalizedPath)
            return true;
        if (matchPath(entry.segments, pathSegments, nullptr))
            return true;
    }
    return false;
}

int Router::routeCount() const
{
    return static_cast<int>(m_routes.size());
}

} // namespace ov
