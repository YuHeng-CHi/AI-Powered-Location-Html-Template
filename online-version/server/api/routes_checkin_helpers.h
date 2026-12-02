// ============================================================
// api/routes_checkin_helpers.h
// 职责：接口分组：checkin_helpers 相关端点（响应走协议 v2 包络）
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#pragma once

// ============================================================
// routes_checkin_helpers.h · 签到路由内部共用工具
// ------------------------------------------------------------
// 从 routes_checkin.cpp 拆出：WPS 报文解析、学生匹配、绑定校验等。
// 只供 routes_checkin*.cpp 使用，不属于对外 API。
// ============================================================

#include "routes.h"

#include "api/api_context.h"
#include "api_common.h"
#include "auth/api_key.h"
#include "core/logging.h"
#include "csv.h"
#include "db/repository.h"
#include "domain/attendance_rules.h"
#include "domain/checkin.h"
#include "http/router.h"
#include "serialize.h"
#include "service/checkin_service.h"
#include "service/staging_service.h"
#include "service/integration_service.h"
#include "service/intent_parser.h"
#include "service/report_service.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <QRandomGenerator>

namespace ov {

checkin::Request buildCheckinRequest(const QJsonObject &body);

QJsonObject checkinResultJson(const checkin::Result &result);

QString normalizeWpsStatus(const QString &text);

QString resolvePersonToStudentNo(const ApiContext &context, const QString &rawPerson,
                                 QString *errorReason);;

HttpResponse importWpsCheckins(const ApiContext &context, const HttpRequest &request,
                               const ApiCaller &caller, const QJsonObject &body);;

void collectWpsFields(const QJsonValue &value, QHash<QString, QString> *out);

QString pickWpsField(const QHash<QString, QString> &fields, const QStringList &aliases);

QString findBindCode(const QJsonValue &value);

HttpResponse handleWpsWebhook(const ApiContext &context, const HttpRequest &request);

QString resolvePersonToStudentNo(const ApiContext &context, const QString &rawPerson,
                                 QString *errorReason);

HttpResponse importWpsCheckins(const ApiContext &context, const HttpRequest &request,
                               const ApiCaller &caller, const QJsonObject &body);

HttpResponse policyRejection(const checkin::Result &result);

bool verifyWechatSignature(const QString &token, const QString &timestamp, const QString &nonce,
                           const QByteArray &body, const QString &signature);

} // namespace ov
