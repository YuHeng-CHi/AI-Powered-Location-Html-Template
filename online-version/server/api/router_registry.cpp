// ============================================================
// api/router_registry.cpp
// 职责：HTTP 接口层：解析请求、鉴权、调用 service、序列化响应（协议 v2：{ok,data,error}）
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#include "api.h"

#include "api/routes.h"
#include "http/router.h"

namespace ov {

// ============================================================
// 汇总注册：main.cpp / service_controller 只调这一个函数。
// 新增一组接口时，在这里多一行即可。
// ============================================================

void installApiRoutes(Router &router, ApiContext &context)
{
    registerPublicRoutes(router, context);
    registerAdminDataRoutes(router, context);
    registerAdminUserRoutes(router, context);
    registerAdminOpsRoutes(router, context);
    registerCheckinRoutes(router, context);
}

} // namespace ov
