#pragma once

namespace ov {

class Router;
class Database;

/// 注册全部 /api/* 路由（health、auth/login、auth/me、auth/logout、report、report/sessions、report/students）。
/// 实现见 server/api/api.cpp（后端数据 Agent 负责）。
void installApiRoutes(Router &router, Database &db);

} // namespace ov
