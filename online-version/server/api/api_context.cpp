// ============================================================
// api/api_context.cpp
// 职责：API 运行时上下文：仓储/服务/会话管理器等依赖集合
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#include "api_context.h"

#include "api_common.h"
#include "auth/api_key.h"
#include "core/logging.h"
#include "db/repository.h"

namespace ov {

bool ApiCaller::hasScope(const QString &scope) const
{
    if (isAdmin())
        return true;
    if (!isClient())
        return false;
    return auth::hasScope(scopes, scope);
}

QString ApiCaller::describe() const
{
    if (isUser())
        return user->username;
    if (isClient())
        return QStringLiteral("client:") + clientName;
    return QStringLiteral("anonymous");
}

ApiCaller resolveCaller(const ApiContext &context, const HttpRequest &request)
{
    ApiCaller caller;
    // 优先 Bearer（脚本/机器调用），没有则回落到 HttpOnly Cookie（浏览器免登录）
    QString token = request.bearerToken();
    if (token.isEmpty())
        token = request.cookie(QString::fromLatin1(kSessionCookie));
    if (token.isEmpty())
        return caller;

    // 机器凭证带固定前缀，避免和 64 位十六进制的用户 Token 混淆
    if (token.startsWith(QLatin1String("ov_")) && context.repository) {
        ApiClientRow client;
        QString error;
        if (context.repository->apiClientByKeyHash(auth::hashApiKey(token), &client, &error)) {
            caller.clientId = client.id;
            caller.clientName = client.name;
            caller.scopes = client.scopes;
            // 记一次使用时间，便于运维判断哪个集成还在跑
            context.repository->touchApiClient(client.id);
        }
        return caller;
    }

    if (context.sessions)
        caller.user = context.sessions->userForToken(token);
    return caller;
}

bool requireAuth(const ApiCaller &caller, HttpResponse *errorResponse)
{
    if (caller.isAuthenticated())
        return true;
    if (errorResponse)
        *errorResponse = unauthorizedResponse();
    return false;
}

bool requireAdmin(const ApiCaller &caller, HttpResponse *errorResponse)
{
    if (!caller.isAuthenticated()) {
        if (errorResponse)
            *errorResponse = unauthorizedResponse();
        return false;
    }
    if (!caller.isAdmin()) {
        if (errorResponse) {
            *errorResponse = HttpResponse::error(
                403, QStringLiteral("forbidden"), QStringLiteral("当前账号没有该操作权限"));
        }
        return false;
    }
    return true;
}

bool requireScope(const ApiCaller &caller, const QString &scope, HttpResponse *errorResponse)
{
    if (!caller.isAuthenticated()) {
        if (errorResponse)
            *errorResponse = unauthorizedResponse();
        return false;
    }
    if (caller.hasScope(scope))
        return true;
    if (errorResponse) {
        *errorResponse = HttpResponse::error(403, QStringLiteral("scope_denied"),
                                            QStringLiteral("缺少权限：") + scope);
    }
    return false;
}

bool requireAdminOrScope(const ApiCaller &caller, const QString &scope,
                         HttpResponse *errorResponse)
{
    if (!caller.isAuthenticated()) {
        if (errorResponse)
            *errorResponse = unauthorizedResponse();
        return false;
    }
    if (caller.isAdmin() || caller.hasScope(scope))
        return true;
    if (errorResponse) {
        *errorResponse = HttpResponse::error(403, QStringLiteral("scope_denied"),
                                            QStringLiteral("缺少权限：") + scope);
    }
    return false;
}

void recordAudit(const ApiContext &context, const HttpRequest &request, const ApiCaller &caller,
                 const QString &action, const QString &detail)
{
    if (!context.repository)
        return;
    QString error;
    const qint64 userId = caller.user ? caller.user->id : 0;
    if (!context.repository->appendAudit(userId, caller.describe(), action, detail,
                                        request.peerAddress, &error)) {
        qWarning().noquote() << "api: 审计写入失败：" << error;
    }
}

} // namespace ov
