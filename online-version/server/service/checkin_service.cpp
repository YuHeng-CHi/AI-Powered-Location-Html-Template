// ============================================================
// service/checkin_service.cpp
// 职责：签到用例：幂等键、状态规范化、写入考勤并记录事件
// 约定：入参做校验，失败返回领域结果/错误信息，不抛异常跨越层
// ============================================================
#include "checkin_service.h"

#include "auth/password.h"
#include "core/logging.h"
#include "db/repository.h"
#include "domain/attendance_rules.h"
#include "domain/geo.h"
#include "integration_service.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTime>

namespace ov {

namespace {

QString evidenceToJson(const QJsonObject &evidence)
{
    return QString::fromUtf8(QJsonDocument(evidence).toJson(QJsonDocument::Compact));
}

QJsonObject evidenceFromJson(const QString &json)
{
    return QJsonDocument::fromJson(json.toUtf8()).object();
}

QDateTime parseIso(const QString &text)
{
    return QDateTime::fromString(text, Qt::ISODate);
}

/// "HH:mm" 当日时刻；非法返回无效 QTime。
QTime parseClock(const QString &text)
{
    return QTime::fromString(text.trimmed(), QStringLiteral("HH:mm"));
}

} // namespace

CheckinService::CheckinService(Repository &repository, IntegrationService &integrations)
    : m_repository(repository)
    , m_integrations(integrations)
{
}

QString CheckinService::composeIdempotencyKey(const checkin::Request &request, qint64 sessionId,
                                              qint64 studentId, const QDateTime &occurredAt)
{
    // 带版本前缀：将来换派生规则时，新旧键不会互相干扰（也不会误判为重复）
    const QString raw = QStringLiteral("v1|%1|%2|%3|%4")
                            .arg(checkin::channelName(request.channel))
                            .arg(sessionId)
                            .arg(studentId)
                            .arg(occurredAt.toSecsSinceEpoch() / 60);
    return QString::fromLatin1(
        QCryptographicHash::hash(raw.toUtf8(), QCryptographicHash::Sha256).toHex());
}

bool CheckinService::resolveSession(const checkin::Request &request, SessionRow *out,
                                    QString *reason, QString *error) const
{
    if (request.sessionId > 0) {
        if (m_repository.sessionById(request.sessionId, out, error))
            return true;
        if (reason)
            *reason = QString::fromLatin1(checkin::reason::kUnknownSession);
        return false;
    }
    if (!request.sessionDate.trimmed().isEmpty()) {
        if (m_repository.sessionByDate(request.sessionDate.trimmed(), out, error))
            return true;
        if (reason)
            *reason = QString::fromLatin1(checkin::reason::kUnknownSession);
        return false;
    }
    // 都没给：取最近一场（微信群"到了"的常见情形）
    bool found = false;
    if (m_repository.latestSession(out, &found, error) && found)
        return true;
    if (reason)
        *reason = QString::fromLatin1(checkin::reason::kUnknownSession);
    return false;
}

bool CheckinService::resolveStudent(const checkin::Request &request, StudentRow *out,
                                    QString *reason, QString *error) const
{
    if (request.studentId > 0) {
        if (m_repository.studentById(request.studentId, out, error))
            return true;
        if (reason)
            *reason = QString::fromLatin1(checkin::reason::kUnknownStudent);
        return false;
    }
    if (!request.studentNo.trimmed().isEmpty()) {
        if (m_repository.studentByNo(request.studentNo.trimmed(), out, error))
            return true;
        if (reason)
            *reason = QString::fromLatin1(checkin::reason::kUnknownStudent);
        return false;
    }
    if (!request.channelUserId.trimmed().isEmpty()) {
        const qint64 studentId = m_repository.studentIdForIdentity(
            checkin::channelName(request.channel), request.channelUserId.trimmed());
        if (studentId > 0 && m_repository.studentById(studentId, out, error))
            return true;
        if (reason)
            *reason = QString::fromLatin1(checkin::reason::kUnknownStudent);
        return false;
    }
    if (reason)
        *reason = QString::fromLatin1(checkin::reason::kUnknownStudent);
    return false;
}

bool CheckinService::withinWindow(const SessionRow &session, const QDateTime &occurredAt) const
{
    const QDate date = QDate::fromString(session.date, Qt::ISODate);
    if (!date.isValid())
        return true;

    QTime start = parseClock(session.windowStart);
    QTime end = parseClock(session.windowEnd);

    if (!start.isValid() || !end.isValid()) {
        // 未显式配置：以 avgTime 为中心，前后各留默认容差
        const QTime midpoint = parseClock(session.avgTime);
        if (!midpoint.isValid())
            return true; // 连基准都没有 → 不做时间限制
        start = midpoint.addSecs(-60 * rules::kDefaultWindowBeforeMinutes);
        end = midpoint.addSecs(60 * rules::kDefaultWindowAfterMinutes);
    }

    const QDateTime from(date, start);
    QDateTime to(date, end);
    if (to <= from) // 跨天（例如 23:50 ~ 00:20）
        to = to.addDays(1);

    return occurredAt >= from && occurredAt <= to;
}

bool CheckinService::withinFence(const SessionRow &session, const QJsonObject &evidence,
                                 QString *reason, QJsonObject *metrics) const
{
    if (session.classroomId <= 0) {
        if (reason)
            *reason = QString::fromLatin1(checkin::reason::kNotConfigured);
        return false;
    }

    ClassroomRow classroom;
    QString error;
    if (!m_repository.classroomById(session.classroomId, &classroom, &error)) {
        if (reason)
            *reason = QString::fromLatin1(checkin::reason::kNotConfigured);
        return false;
    }

    if (evidence.value(QStringLiteral("mock")).toBool(false)) {
        if (reason)
            *reason = QString::fromLatin1(checkin::reason::kUntrustedSource);
        return false;
    }
    const QString source = evidence.value(QStringLiteral("source")).toString();
    if (source.isEmpty())
        return true; // 未声明来源：放行（例如室内 Wi-Fi 辅助定位），由精度判定兜底
    if (source != QLatin1String("gps") && source != QLatin1String("wifi")
        && source != QLatin1String("network")) {
        if (reason)
            *reason = QString::fromLatin1(checkin::reason::kUntrustedSource);
        return false;
    }

    geo::Point student;
    student.latitude = evidence.value(QStringLiteral("latitude")).toDouble(0.0);
    student.longitude = evidence.value(QStringLiteral("longitude")).toDouble(0.0);
    if (!student.isValid()) {
        if (reason)
            *reason = QString::fromLatin1(checkin::reason::kUntrustedSource);
        return false;
    }

    geo::Point center;
    center.latitude = classroom.latitude;
    center.longitude = classroom.longitude;

    const int accuracy = evidence.value(QStringLiteral("accuracyM")).toInt(999999);
    const geo::FenceResult fence =
        geo::evaluate(student, center, classroom.radiusM, accuracy, classroom.accuracyLimitM);
    if (metrics) {
        metrics->insert(QStringLiteral("distanceM"), fence.distanceM);
        metrics->insert(QStringLiteral("accuracyM"), accuracy);
        metrics->insert(QStringLiteral("classroomId"), QJsonValue(classroom.id));
        metrics->insert(QStringLiteral("radiusM"), classroom.radiusM);
    }
    if (!fence.inside) {
        if (reason)
            *reason = fence.reason;
        return false;
    }
    return true;
}

bool CheckinService::plausibleTravel(qint64 studentId, const QJsonObject &evidence,
                                     const QDateTime &occurredAt) const
{
    const double latitude = evidence.value(QStringLiteral("latitude")).toDouble(0.0);
    const double longitude = evidence.value(QStringLiteral("longitude")).toDouble(0.0);
    if (latitude == 0.0 && longitude == 0.0)
        return true;

    CheckinEventRow previous;
    bool found = false;
    QString error;
    if (!m_repository.latestEventForStudent(studentId, &previous, &found, &error) || !found)
        return true;

    const QJsonObject previousEvidence = evidenceFromJson(previous.evidenceJson);
    const double prevLat = previousEvidence.value(QStringLiteral("latitude")).toDouble(0.0);
    const double prevLng = previousEvidence.value(QStringLiteral("longitude")).toDouble(0.0);
    if (prevLat == 0.0 && prevLng == 0.0)
        return true;

    const QDateTime previousAt = parseIso(previous.occurredAt);
    if (!previousAt.isValid())
        return true;

    geo::Point from;
    from.latitude = prevLat;
    from.longitude = prevLng;
    geo::Point to;
    to.latitude = latitude;
    to.longitude = longitude;

    const qint64 seconds = previousAt.secsTo(occurredAt);
    if (seconds <= 0)
        return true;
    return geo::impliedSpeedKmh(from, to, seconds) <= 200.0;
}

checkin::Result CheckinService::submit(const checkin::Request &originalRequest,
                                       const QString &actor, const QString &ip)
{
    // 复制一份：碰撞检测等策略可能需要往 evidence 里补信息
    checkin::Request request = originalRequest;
    checkin::Result result;
    const QDateTime now = auth::appNow();
    const QDateTime occurredAt = request.occurredAt.isValid() ? request.occurredAt : now;

    // ---- 1) 定位场次与学生 ----
    SessionRow session;
    QString reason;
    QString error;
    if (!resolveSession(request, &session, &reason, &error)) {
        result.outcome = checkin::Outcome::Rejected;
        result.reason = reason.isEmpty() ? QString::fromLatin1(checkin::reason::kUnknownSession)
                                         : reason;
        result.message = QStringLiteral("找不到对应的签到场次");
        return result;
    }

    StudentRow student;
    if (!resolveStudent(request, &student, &reason, &error)) {
        result.outcome = checkin::Outcome::Rejected;
        result.reason = reason.isEmpty() ? QString::fromLatin1(checkin::reason::kUnknownStudent)
                                         : reason;
        result.message = QStringLiteral("无法把这次签到对应到具体学生");
        return result;
    }

    // ---- 2) 幂等 ----
    QString key = request.idempotencyKey.trimmed();
    if (key.isEmpty())
        key = composeIdempotencyKey(request, session.id, student.id, occurredAt);

    // ---- 2.1) 选一个可用的幂等键 ----
    // 规则：
    //   - 键不存在                → 用它
    //   - 键存在且是本人已接受的记录 → 重复签到，直接返回
    //   - 键存在但是"被拒绝"的记录  → 不能占用，换下一个候选键重试
    //     （否则先被时间窗拒一次，之后开补录就永远补不进来）
    //   - 键存在但属于别人/别场    → 视为碰撞，换下一个候选键
    {
        const QString baseKey = key;
        bool decided = false;
        for (int n = 0; n < 8 && !decided; ++n) {
            const QString candidate =
                n == 0 ? baseKey : baseKey + QStringLiteral("-r%1").arg(n);
            CheckinEventRow found;
            const bool exists =
                m_repository.checkinEventByIdempotencyKey(candidate, &found, &error);
            if (!exists) {
                key = candidate;
                decided = true;
                break;
            }

            const bool sameTarget =
                found.sessionId == session.id && found.studentId == student.id;
            const bool wasRejected = found.result == QLatin1String("rejected");

            if (sameTarget && !wasRejected) {
                result.outcome = checkin::Outcome::Duplicate;
                result.reason = found.reason;
                result.message = QStringLiteral("这条签到已经处理过了");
                result.event = found;
                result.session = session;
                return result;
            }

            if (!sameTarget) {
                qWarning().noquote()
                    << QStringLiteral("checkin: 幂等键碰撞（key=%1 现有=会话%2/学生%3 "
                                      "新=会话%4/学生%5），改用候选键 %6")
                           .arg(baseKey.left(12))
                           .arg(found.sessionId)
                           .arg(found.studentId)
                           .arg(session.id)
                           .arg(student.id)
                           .arg(candidate);
            }
            key = candidate;
        }
        if (!decided) {
            // 8 个候选都占着：退化成时间戳后缀，保证能写进去
            key = baseKey + QStringLiteral("-x%1").arg(now.toMSecsSinceEpoch());
            qWarning().noquote()
                << QStringLiteral("checkin: 幂等键候选耗尽，改用 %1").arg(key.left(28));
        }
    }

    // 事件骨架：无论接受与否都要落库（审计与申诉依据）
    CheckinEventRow event;
    event.channel = checkin::channelName(request.channel);
    event.sessionId = session.id;
    event.studentId = student.id;
    event.status = request.status;
    event.occurredAt = occurredAt.toString(Qt::ISODate);
    event.receivedAt = now.toString(Qt::ISODate);
    event.confidence = qBound(0.0, request.confidence, 1.0);
    event.idempotencyKey = key;

    QJsonObject evidence = request.evidence;
    evidence.insert(QStringLiteral("actor"), actor);
    evidence.insert(QStringLiteral("ip"), ip);

    const auto reject = [&](const QString &code, const QString &message) -> checkin::Result {
        event.result = checkin::outcomeName(checkin::Outcome::Rejected);
        event.reason = code;
        event.evidenceJson = evidenceToJson(evidence);
        QString insertError;
        if (!m_repository.insertCheckinEvent(event, &event.id, &insertError))
            qWarning().noquote() << "checkin: 写入拒绝事件失败：" << insertError;

        result.outcome = checkin::Outcome::Rejected;
        result.reason = code;
        result.message = message;
        result.event = event;
        result.session = session;
        return result;
    };

    // ---- 3) 策略 ----
    if (!rules::isValidStatus(request.status))
        return reject(QString::fromLatin1(checkin::reason::kInvalidStatus),
                      QStringLiteral("签到状态不合法：") + request.status);

    if (!request.force) {
        if (!withinWindow(session, occurredAt))
            return reject(QString::fromLatin1(checkin::reason::kOutOfWindow),
                          QStringLiteral("不在签到时间窗内"));

        if (request.channel == checkin::Channel::Geo) {
            QJsonObject metrics;
            if (!withinFence(session, evidence, &reason, &metrics)) {
                evidence.insert(QStringLiteral("geo"), metrics);
                return reject(reason.isEmpty()
                                  ? QString::fromLatin1(checkin::reason::kOutOfFence)
                                  : reason,
                              QStringLiteral("位置校验未通过"));
            }
            evidence.insert(QStringLiteral("geo"), metrics);
        }

        if (!plausibleTravel(student.id, evidence, occurredAt))
            return reject(QString::fromLatin1(checkin::reason::kImpossibleTravel),
                          QStringLiteral("与上一条签到位置相差过大，疑似异常"));
    }

    // 不允许用更弱的证据覆盖更强的记录（例如已到场又被改请假）
    AttendanceRow current;
    if (m_repository.attendanceOf(session.id, student.id, &current, &error)
        && !current.status.isEmpty()
        && rules::statusRank(current.status) > rules::statusRank(request.status)
        && !request.force) {
        return reject(QString::fromLatin1(checkin::reason::kDowngradeDenied),
                      QStringLiteral("已有更可信的考勤记录（%1），未覆盖").arg(current.status));
    }

    // ---- 4) 写考勤（Repository 内部会重算场次统计） ----
    if (!m_repository.setAttendance(session.id, student.id, request.status, &error)) {
        event.result = checkin::outcomeName(checkin::Outcome::Rejected);
        event.reason = QStringLiteral("write_failed");
        event.evidenceJson = evidenceToJson(evidence);
        QString insertError;
        m_repository.insertCheckinEvent(event, &event.id, &insertError);
        result.outcome = checkin::Outcome::Rejected;
        result.reason = QStringLiteral("write_failed");
        result.message = QStringLiteral("写入考勤失败：") + error;
        return result;
    }

    // ---- 4.1) 备注随状态一起落库 ----
    // WPS 推送里的「备注: 去看演唱会」以前只进事件证据，考勤明细的 note 是空的，
    // 控制台/网页的备注列就永远显示空白。空备注不覆盖已有备注。
    const QString note = request.note.trimmed();
    if (!note.isEmpty()
        && !m_repository.setAttendanceNote(session.id, student.id, note, &error)) {
        qWarning().noquote() << "checkin: 写入备注失败：" << error;
    }

    // ---- 5) 落事件 ----
    event.result = checkin::outcomeName(checkin::Outcome::Accepted);
    event.evidenceJson = evidenceToJson(evidence);
    if (!m_repository.insertCheckinEvent(event, &event.id, &error))
        qWarning().noquote() << "checkin: 写入事件失败：" << error;

    m_repository.sessionById(session.id, &session, nullptr);
    m_repository.attendanceOf(session.id, student.id, &current, nullptr);

    result.outcome = checkin::Outcome::Accepted;
    result.message = QStringLiteral("签到已记录");
    result.event = event;
    result.session = session;
    result.attendance = current;

    // ---- 6) 通知外部（WPS 回写 / 微信群回执） ----
    QJsonObject payload;
    payload.insert(QStringLiteral("eventId"), QJsonValue(event.id));
    payload.insert(QStringLiteral("channel"), event.channel);
    payload.insert(QStringLiteral("sessionId"), QJsonValue(session.id));
    payload.insert(QStringLiteral("classDate"), session.date);
    payload.insert(QStringLiteral("course"), session.course);
    payload.insert(QStringLiteral("studentNo"), student.studentNo);
    payload.insert(QStringLiteral("studentName"), student.name);
    payload.insert(QStringLiteral("status"), request.status);
    payload.insert(QStringLiteral("present"), session.present);
    payload.insert(QStringLiteral("total"), session.total);
    payload.insert(QStringLiteral("rate"), session.rate);
    QString outboxError;
    if (!m_integrations.enqueue(IntegrationService::topicAttendanceChanged(), payload,
                                &outboxError)) {
        qWarning().noquote() << "checkin: 出箱投递失败（不影响签到）：" << outboxError;
    }

    qInfo().noquote() << QStringLiteral("checkin: %1 %2 %3 → %4（%5）")
                             .arg(event.channel,
                                  session.date,
                                  student.name,
                                  request.status,
                                  QString::number(event.confidence, 'f', 2));
    return result;
}

} // namespace ov
