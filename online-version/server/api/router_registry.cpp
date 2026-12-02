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
