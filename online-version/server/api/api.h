#pragma once

#include "api/api_context.h"
#include "core/version.h"

namespace ov {

class Router;

/// 注册全部 /api/* 路由。实现在 router_registry.cpp，按资源拆到 routes_*.cpp。
///   - 公共：/api/health、/api/auth/login
///   - 登录态：/api/auth/**、/api/report*、/api/export/*
///   - 后台：/api/admin/**
///   - 签到：/api/checkin、/api/checkin/events、/api/geo/*、/api/integrations/*
void installApiRoutes(Router &router, ApiContext &context);

} // namespace ov
