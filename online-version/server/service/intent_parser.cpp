// ============================================================
// service/intent_parser.cpp
// 职责：业务用例层：编排仓储与外部集成，承接 api 层调用
// 约定：入参做校验，失败返回领域结果/错误信息，不抛异常跨越层
// ============================================================
#include "intent_parser.h"

#include <QJsonValue>
#include <QStringList>

namespace ov::intent {

namespace {

bool containsAny(const QString &text, const QStringList &words)
{
    for (const QString &word : words) {
        if (text.contains(word))
            return true;
    }
    return false;
}

} // namespace

Intent parseRuleBased(const QString &text)
{
    Intent intent;
    intent.action = QStringLiteral("none");

    const QString normalized = text.trimmed();
    if (normalized.isEmpty())
        return intent;

    // 请假优先于到勤："今天请假不去了" 里也含"去了"，所以顺序不能反。
    if (containsAny(normalized, {QStringLiteral("请假"), QStringLiteral("不来了"),
                                 QStringLiteral("有事"), QStringLiteral("病假")})) {
        intent.action = QStringLiteral("leave");
        intent.status = QStringLiteral("leave");
        intent.confidence = 0.85;
        intent.reason = QStringLiteral("命中请假关键词");
        return intent;
    }

    if (containsAny(normalized, {QStringLiteral("到了"), QStringLiteral("签到"),
                                 QStringLiteral("打卡"), QStringLiteral("来了"),
                                 QStringLiteral("在教室"), QStringLiteral("+1")})) {
        intent.action = QStringLiteral("checkin");
        intent.status = containsAny(normalized, {QStringLiteral("迟到"), QStringLiteral("晚点")})
            ? QStringLiteral("late")
            : QStringLiteral("present");
        intent.confidence = 0.8;
        intent.reason = QStringLiteral("命中签到关键词");
        // "帮我签到" / "替张三签到"：只标记意图，是否允许由上层权限判断
        if (containsAny(normalized, {QStringLiteral("帮我"), QStringLiteral("替")})) {
            intent.forOther = true;
            intent.confidence = 0.6;
        }
        return intent;
    }

    if (containsAny(normalized, {QStringLiteral("出勤率"), QStringLiteral("查一下"),
                                 QStringLiteral("多少")})) {
        intent.action = QStringLiteral("query");
        intent.confidence = 0.7;
        intent.reason = QStringLiteral("命中查询关键词");
        return intent;
    }

    return intent;
}

Intent parseFromLlmJson(const QJsonObject &object)
{
    Intent intent;
    intent.action = QStringLiteral("none");

    const QString action = object.value(QStringLiteral("action")).toString().trimmed().toLower();
    // 白名单：模型输出的任何其它动作一律作废
    if (action != QLatin1String("checkin") && action != QLatin1String("leave")
        && action != QLatin1String("query")) {
        intent.reason = QStringLiteral("动作不在白名单，已忽略");
        return intent;
    }
    intent.action = action;

    const double confidence = object.value(QStringLiteral("confidence")).toDouble(0.0);
    intent.confidence = qBound(0.0, confidence, 1.0);
    if (intent.confidence < kMinConfidence) {
        intent.action = QStringLiteral("none");
        intent.reason = QStringLiteral("置信度不足，转澄清");
        return intent;
    }

    const QString status = object.value(QStringLiteral("status")).toString().trimmed().toLower();
    if (action == QLatin1String("checkin")) {
        intent.status = (status == QLatin1String("late")) ? QStringLiteral("late")
                                                          : QStringLiteral("present");
    } else if (action == QLatin1String("leave")) {
        intent.status = QStringLiteral("leave");
    }

    const QJsonObject session = object.value(QStringLiteral("session")).toObject();
    intent.sessionDate = session.value(QStringLiteral("date")).toString().trimmed();
    intent.sessionCourse = session.value(QStringLiteral("course")).toString().trimmed();

    const QJsonObject target = object.value(QStringLiteral("target")).toObject();
    if (target.value(QStringLiteral("mode")).toString() == QLatin1String("other")) {
        intent.forOther = true;
        intent.targetName = target.value(QStringLiteral("name")).toString().trimmed();
        // 代签一律降到最低置信度，交给权限层显式判断
        intent.confidence = qMin(intent.confidence, kMinConfidence);
    }

    intent.reason = object.value(QStringLiteral("reason")).toString();
    return intent;
}

QJsonObject llmContractExample()
{
    QJsonObject session;
    session.insert(QStringLiteral("date"), QStringLiteral("2026-12-01"));
    session.insert(QStringLiteral("course"), QStringLiteral("线性代数"));

    QJsonObject target;
    target.insert(QStringLiteral("mode"), QStringLiteral("self"));
    target.insert(QStringLiteral("name"), QStringLiteral(""));

    QJsonObject object;
    object.insert(QStringLiteral("action"), QStringLiteral("checkin"));
    object.insert(QStringLiteral("confidence"), 0.93);
    object.insert(QStringLiteral("session"), session);
    object.insert(QStringLiteral("status"), QStringLiteral("present"));
    object.insert(QStringLiteral("target"), target);
    object.insert(QStringLiteral("reason"), QStringLiteral("用户说『到了』"));
    return object;
}

} // namespace ov::intent
