// ============================================================
// api/routes.h
// 职责：HTTP 接口层：解析请求、鉴权、调用 service、序列化响应（协议 v2：{ok,data,error}）
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#pragma once

// ============================================================
// 路由注册总表：一眼看完本服务暴露了哪些接口面。
// 每个 registerXxxRoutes 的实现见同名 routes_xxx.cpp。
// ============================================================

namespace ov {

class Router;
struct ApiContext;

/// 公共 + 登录态：health / auth / report / export
void registerPublicRoutes(Router &router, ApiContext &context);
/// 后台：学生 / 场次 / 考勤 / 座位
void registerAdminDataRoutes(Router &router, ApiContext &context);
/// 后台：用户
void registerAdminUserRoutes(Router &router, ApiContext &context);
/// 后台：日志 / 审计 / 数据库 / 设置 / 导入导出 / 备份
void registerAdminOpsRoutes(Router &router, ApiContext &context);
/// 签到：统一入口 / 事件流 / 教室 / 机器凭证 / 身份绑定 / 集成
void registerCheckinRoutes(Router &router, ApiContext &context);
void registerCheckinRoomsRoutes(Router &router, ApiContext &context);
void registerCheckinWpsRoutes(Router &router, ApiContext &context);

} // namespace ov
