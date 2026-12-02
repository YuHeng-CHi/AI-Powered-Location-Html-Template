// ============================================================
// api/api_common.h
// 职责：HTTP 接口层：解析请求、鉴权、调用 service、序列化响应（协议 v2：{ok,data,error}）
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#pragma once

// ============================================================
// API 层公共工具：响应信封、请求解析、下载响应。
// 与"调用者"相关的东西在 api_context.h（ApiCaller / 守卫 / 审计）。
// ============================================================

#include "http/http_types.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace ov {

// ---------------- 响应构造 ----------------
HttpResponse jsonOk(const QJsonObject &extra = QJsonObject());

// ---------------- 统一响应包络（协议 v2） ----------------
// 新接口一律返回 { ok, data, error }：
//   成功：{ "ok": true,  "data": {...}, "error": null }
//   失败：{ "ok": false, "data": null, "error": { "code": "...", "message": "..." } }
// 错误码取值见 core/error_codes.h；旧接口暂保持平铺字段，后续逐个迁移。
HttpResponse ok(const QJsonObject &data = QJsonObject());
HttpResponse fail(int status, const QString &code, const QString &message);
/// 平滑迁移用：旧字段平铺 + 额外 data 包络（前端两种形状都能吃）
HttpResponse okDual(const QJsonObject &payload);
HttpResponse badRequest(const QString &message);
HttpResponse unauthorizedResponse();
HttpResponse forbiddenResponse();
HttpResponse notFoundResponse(const QString &message = QString());
HttpResponse conflictResponse(const QString &message);
HttpResponse internalError(const QString &detail = QString());

// ---------------- 请求解析 ----------------
/// 解析请求体为 JSON 对象；失败时填好 errorResponse 并返回 false。
bool parseJsonObject(const HttpRequest &request, QJsonObject *out, HttpResponse *errorResponse);
/// ?limit= 解析：缺省 def，1..max 截断；非法返回 -1。
int parseLimitParam(const HttpRequest &request, int def, int max);
/// ?offset= 解析：缺省 0，负数按 0 处理。
int parseOffsetParam(const HttpRequest &request);
/// 路径参数 /:id 解析为正整数，非法返回 -1。
qint64 parseIdParam(const HttpRequest &request, const QString &name = QStringLiteral("id"));

/// 从请求体取行数据：优先 rows 数组，其次 csv 文本（服务端解析，白名单表头）。
/// fieldAliases 每项 = 「JSON 字段名 + 可接受的表头名」，第一项作为 JSON 键。
bool extractRows(const QJsonObject &body, const QVector<QStringList> &fieldAliases,
                 QJsonArray *out, HttpResponse *errorResponse);

/// 便捷构造表头别名列表：headerAliases({"date", "日期"})。
QStringList headerAliases(std::initializer_list<const char *> names);

/// 会话 Cookie 名称（HttpOnly，前端拿不到，防 XSS 偷令牌）。
inline constexpr const char *kSessionCookie = "ov_session";

/// Set-Cookie：写入会话（maxAgeSeconds<=0 表示会话级）。
QString sessionCookie(const QString &token, int maxAgeSeconds);
/// Set-Cookie：清除会话。
QString clearedSessionCookie();

/// 生成带 UTF-8 文件名的下载响应（同时给出 ASCII 回退名）。
HttpResponse attachmentResponse(const QByteArray &content, const QString &contentType,
                                const QString &utf8FileName, const QString &asciiFileName);

} // namespace ov
