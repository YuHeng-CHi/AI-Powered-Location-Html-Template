// ============================================================
// core/error_codes.h
// 职责：基础设施：运行配置、日志、运行时状态
// 约定：全局单例需线程安全，测试可通过 reset 钩子重置
// ============================================================
#pragma once

// ============================================================
// core/error_codes.h · 统一错误码
// - 后端所有 API 的 error.code 只能取这里的值
// - 前端 web/src/js/core/error-codes.js 保持同名同步
// - 新增错误码：先加这里，再改前端，最后改文档
// ============================================================

#include <QString>

namespace ov::errors {

// 鉴权
inline constexpr auto AuthInvalidCredentials = "AUTH_INVALID_CREDENTIALS";
inline constexpr auto AuthTokenExpired = "AUTH_TOKEN_EXPIRED";
inline constexpr auto AuthForbidden = "AUTH_FORBIDDEN";
inline constexpr auto AuthAccessRequired = "AUTH_ACCESS_REQUIRED";

// 参数校验
inline constexpr auto ValidationMissingField = "VALIDATION_MISSING_FIELD";
inline constexpr auto ValidationInvalidField = "VALIDATION_INVALID_FIELD";

// 资源
inline constexpr auto NotFoundResource = "NOT_FOUND_RESOURCE";
inline constexpr auto ConflictDuplicate = "CONFLICT_DUPLICATE";

// 签到业务
inline constexpr auto CheckinRejectedWindow = "CHECKIN_REJECTED_WINDOW";
inline constexpr auto CheckinRejectedDuplicate = "CHECKIN_REJECTED_DUPLICATE";
inline constexpr auto CheckinRejectedStatus = "CHECKIN_REJECTED_STATUS";

// 外部集成
inline constexpr auto IntegrationInvalidToken = "INTEGRATION_INVALID_TOKEN";
inline constexpr auto IntegrationUnsupported = "INTEGRATION_UNSUPPORTED";

// 兜底
inline constexpr auto InternalError = "INTERNAL_ERROR";

} // namespace ov::errors
