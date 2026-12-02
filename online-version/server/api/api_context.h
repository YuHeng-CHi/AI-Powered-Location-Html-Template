// ============================================================
// api/api_context.h
// 职责：HTTP 接口层：解析请求、鉴权、调用 service、序列化响应（协议 v2：{ok,data,error}）
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#pragma once

// ============================================================
// ApiContext：一次请求能看到的全部依赖。
// 路由函数只接收 (Router&, ApiContext&)，不再各自捕获 4~5 个引用，
// 新增一个服务时只改这里 + 装配处，不用动所有 handler。
// ============================================================

#include "api_common.h"
#include "auth/session.h"

#include <QString>
#include <optional>

namespace ov {

class Database;
class Repository;
class ReportService;
class CheckinService;
class IntegrationService;
class StagingService;

/// 调用者身份：人类用户（Bearer token）或机器凭证（API Key，ov_ 前缀）二选一。
struct ApiCaller
{
    std::optional<auth::AuthUser> user;

    qint64 clientId = 0;
    QString clientName;
    QString scopes;

    bool isUser() const { return user.has_value(); }
    bool isClient() const { return clientId > 0; }
    bool isAuthenticated() const { return isUser() || isClient(); }
    bool isAdmin() const { return user && user->role == QLatin1String("admin"); }
    bool hasScope(const QString &scope) const;
    QString describe() const;
};

/// 请求上下文（由 Application 持有，生命周期长于 Router）。
struct ApiContext
{
    Database *database = nullptr;
    Repository *repository = nullptr;
    ReportService *report = nullptr;
    CheckinService *checkin = nullptr;
    IntegrationService *integrations = nullptr;
    StagingService *staging = nullptr;
    std::shared_ptr<auth::SessionManager> sessions;
};

/// 解析 Bearer：ov_ 前缀视为机器凭证，其余按用户 Token 处理。
ApiCaller resolveCaller(const ApiContext &context, const HttpRequest &request);

// ---- 守卫：失败时填充 errorResponse 并返回 false ----
bool requireAuth(const ApiCaller &caller, HttpResponse *errorResponse);
bool requireAdmin(const ApiCaller &caller, HttpResponse *errorResponse);
bool requireScope(const ApiCaller &caller, const QString &scope, HttpResponse *errorResponse);
/// 管理员或具备该 scope 的机器凭证（例如 /api/checkin 允许 Bot 调用）。
bool requireAdminOrScope(const ApiCaller &caller, const QString &scope,
                         HttpResponse *errorResponse);

/// 写一条操作审计（失败只记日志，不打断业务）。
void recordAudit(const ApiContext &context, const HttpRequest &request, const ApiCaller &caller,
                 const QString &action, const QString &detail);

} // namespace ov
