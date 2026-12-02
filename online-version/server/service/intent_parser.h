// ============================================================
// service/intent_parser.h
// 职责：业务用例层：编排仓储与外部集成，承接 api 层调用
// 约定：入参做校验，失败返回领域结果/错误信息，不抛异常跨越层
// ============================================================
#pragma once

// ============================================================
// 意图解析：微信群一句话 → 结构化签到意图。
//
// 两种实现：
//   parseRuleBased()   纯规则，零依赖，今天就能用（"到了""请假"）；
//   parseFromLlmJson() 大模型的输出只有通过这里的硬约束才会被采纳。
//
// 注意：模型只产出"意图"，绝不产出 SQL / 学生 ID / 越权指令。
// ============================================================

#include <QJsonObject>
#include <QString>

namespace ov::intent {

/// 归一化后的意图。
struct Intent
{
    QString action;        ///< checkin | leave | query | none
    double confidence = 0.0;
    QString status;        ///< present / late / leave（仅 checkin/leave 有效）
    QString sessionDate;   ///< 可空：用户提到的日期
    QString sessionCourse; ///< 可空：用户提到的课程
    bool forOther = false; ///< 是否替别人签到（仅管理员允许）
    QString targetName;    ///< forOther 时的姓名
    QString reason;        ///< 给日志看的解释
};

/// 规则解析：命中常见中文说法，未命中返回 action=none。
Intent parseRuleBased(const QString &text);

/// 大模型结构化输出的硬约束校验；不合规一律降级为 action=none。
Intent parseFromLlmJson(const QJsonObject &object);

/// 给大模型的提示契约（同时也是文档里的示例）。
QJsonObject llmContractExample();

/// 置信度低于该值时视为"没听懂"，回澄清话术。
inline constexpr double kMinConfidence = 0.6;

} // namespace ov::intent
