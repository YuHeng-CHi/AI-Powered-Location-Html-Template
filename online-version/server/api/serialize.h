// ============================================================
// api/serialize.h
// 职责：HTTP 接口层：解析请求、鉴权、调用 service、序列化响应（协议 v2：{ok,data,error}）
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#pragma once

// ============================================================
// 序列化：领域对象 → API 的 JSON 形状。
// 只做字段映射，不做业务判断；所有路由共用同一套，避免
// admin_api 与 report 各写一份"差不多的" JSON。
// ============================================================

#include "auth/session.h"
#include "domain/models.h"

#include <QJsonObject>
#include <QString>

namespace ov::api {

/// "2026-11-27" → "11/27"（报告里展示用的场次号）。
QString displayDate(const QString &isoDate);

QJsonObject toJson(const StudentRow &row);
QJsonObject toJson(const SessionRow &row);        ///< 含 date(ISO) + dateLabel
QJsonObject toJson(const UserRow &row);
QJsonObject toJson(const AuditRow &row);
QJsonObject toJson(const ClassroomRow &row);
QJsonObject toJson(const ApiClientRow &row);
QJsonObject toJson(const IdentityRow &row);
QJsonObject toJson(const CheckinEventRow &row);
QJsonObject toJson(const auth::AuthUser &user);

} // namespace ov::api
