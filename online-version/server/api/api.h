// ============================================================
// api/api.h
// 职责：HTTP 接口层：解析请求、鉴权、调用 service、序列化响应（协议 v2：{ok,data,error}）
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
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
