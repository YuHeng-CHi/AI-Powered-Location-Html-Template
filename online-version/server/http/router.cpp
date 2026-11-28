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

} // namespace

namespace ov {

void Router::add(const QString &method, const QString &path, Handler handler)
{
    Entry entry;
    entry.method = method.toUpper();
    entry.path = normalizePath(path);
    entry.handler = std::move(handler);
    m_routes.append(std::move(entry));
}

bool Router::dispatch(const HttpRequest &request, HttpResponse *response) const
{
    if (!response)
        return false;
    const QString method = request.method.toUpper();
    const QString path = normalizePath(request.path);
    for (const Entry &entry : m_routes) {
        if (entry.path != path)
            continue;
        const bool methodMatches = entry.method == method
            || (method == QLatin1String("HEAD") && entry.method == QLatin1String("GET"));
        if (!methodMatches)
            continue;
        *response = entry.handler(request);
        return true;
    }
    return false;
}

bool Router::hasPath(const QString &path) const
{
    const QString normalized = normalizePath(path);
    for (const Entry &entry : m_routes) {
        if (entry.path == normalized)
            return true;
    }
    return false;
}

int Router::routeCount() const
{
    return m_routes.size();
}

} // namespace ov
