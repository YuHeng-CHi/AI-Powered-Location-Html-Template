// ============================================================
// service/staging_service.cpp
// 职责：暂存池用例：按 aid 幂等暂存、归档到场次、过期清理
// 约定：入参做校验，失败返回领域结果/错误信息，不抛异常跨越层
// ============================================================
#include "service/staging_service.h"

#include "db/repository.h"
#include "service/checkin_service.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>

namespace ov {

StagingService::StagingService(Repository &repository, CheckinService &checkin)
    : m_repository(repository)
    , m_checkin(checkin)
{
}

int StagingService::idleMinutes() const
{
    const int configured =
        m_repository.setting(QStringLiteral("wps.autoArchiveMinutes")).toInt();
    return configured > 0 ? configured : 30;
}

qint64 StagingService::resolveTargetSession(const QString &isoDate, QString *error) const
{
    const qint64 pinned = m_repository.setting(QStringLiteral("wps.sessionId")).toLongLong();
    if (pinned > 0)
        return pinned;

    SessionRow session;
    QString dbError;
    if (!isoDate.isEmpty() && m_repository.sessionByDate(isoDate, &session, &dbError))
        return session.id;

    // 不猜：没有显式定向、也没有当天场次时保持「Free（待定向）」，
    // 由老师在看板上手动指定，避免把数据糊到上一节课。
    if (error)
        *error = QStringLiteral("未定向：请在 WPS 面板选择目标场次");
    return 0;
}

bool StagingService::stage(const QString &aid, const QString &person, const QString &status,
                           const QString &note, const QString &rawJson, StagingRow *out,
                           QString *error)
{
    const QString trimmedPerson = person.trimmed();
    if (trimmedPerson.isEmpty()) {
        if (error)
            *error = QStringLiteral("缺少打卡人信息");
        return false;
    }

    StagingRow row;
    row.person = trimmedPerson;
    row.status = status.isEmpty() ? QStringLiteral("present") : status;
    row.note = note;
    row.rawJson = rawJson;
    row.pushedAt = QDateTime::currentDateTime().toString(Qt::ISODate);
    row.outcome = QStringLiteral("staged");

    // 解析打卡人：纯数字当学号，否则按姓名在名单里找
    static const QRegularExpression digits(QStringLiteral("^[0-9]{6,}$"));
    QString dbError;
    if (digits.match(trimmedPerson).hasMatch()) {
        row.studentNo = trimmedPerson;
    } else {
        QVector<StudentRow> students;
        if (m_repository.listStudents(QString(), &students, &dbError)) {
            const QString target = trimmedPerson.simplified();
            QString matchedNo;
            int hits = 0;
            for (const StudentRow &student : students) {
                if (student.name.trimmed() != target)
                    continue;
                ++hits;
                matchedNo = student.studentNo;
            }
            if (hits == 1)
                row.studentNo = matchedNo;
            else if (hits > 1)
                row.message = QStringLiteral("重名，请改填学号");
        }
    }

    if (row.studentNo.isEmpty()) {
        row.outcome = QStringLiteral("unresolved");
        if (row.message.isEmpty())
            row.message = QStringLiteral("名单里没有「%1」").arg(trimmedPerson);
    } else {
        StudentRow student;
        if (m_repository.studentByNo(row.studentNo, &student, &dbError)) {
            row.studentId = student.id;
            row.studentName = student.name;
        } else {
            row.outcome = QStringLiteral("unresolved");
            row.message = QStringLiteral("学号 %1 不在名单里").arg(row.studentNo);
        }
    }

    row.aid = aid.trimmed();

    // ---- 同一答卷再次推送：学生修改了答案 ----
    if (!row.aid.isEmpty()) {
        StagingRow existing;
        QString lookupError;
        if (m_repository.stagingByAid(row.aid, &existing, &lookupError)) {
            const bool wasArchived = !existing.archivedAt.isEmpty();
            QStringList syncNotes;   // 这次修改对考勤做了什么，写回暂存记录供界面显示

            // 已归档的答卷改答案：同步修正考勤。
            // 顺序很重要：先写新学生，成功后再撤销旧学生，
            // 这样新记录被拒绝时不会先把旧考勤删空。
            if (wasArchived && existing.sessionId > 0 && row.studentId > 0) {
                QString ownerKey;
                QString checkError;
                if (hasForeignCheckin(existing.sessionId, row.studentId, existing.id, &ownerKey,
                                      &checkError)) {
                    syncNotes << QStringLiteral("%1 在本次课已有其他渠道的签到，未覆盖")
                                     .arg(row.studentName.isEmpty() ? row.studentNo
                                                                    : row.studentName);
                    qWarning().noquote()
                        << QStringLiteral("staging: 答卷 %1 改人后目标学生 %2 已有其他来源签到"
                                          "（key=%3），未覆盖")
                               .arg(row.aid, row.studentNo, ownerKey.left(24));
                } else {
                    checkin::Request request;
                    request.channel = checkin::Channel::Wps;
                    request.sessionId = existing.sessionId;
                    request.studentNo = row.studentNo;
                    request.status = row.status;
                    request.note = row.note;   // 改答案时备注也要跟着改
                    request.force = true;      // 改答案发生在归档之后，不受时间窗限制
                    request.idempotencyKey = QStringLiteral("wps-stage-%1-edit-%2")
                                                 .arg(existing.id)
                                                 .arg(existing.editCount + 1);
                    QJsonObject evidence;
                    evidence.insert(QStringLiteral("source"), QStringLiteral("wps-staging-edit"));
                    evidence.insert(QStringLiteral("stagedId"), existing.id);
                    evidence.insert(QStringLiteral("person"), row.person);
                    evidence.insert(QStringLiteral("edited"), true);
                    request.evidence = evidence;
                    const checkin::Result result = m_checkin.submit(
                        request, QStringLiteral("wps-edit"), QStringLiteral("webhook"));
                    if (result.outcome == checkin::Outcome::Rejected) {
                        syncNotes << QStringLiteral("考勤更新被拒绝：%1").arg(result.message);
                        qWarning().noquote()
                            << QStringLiteral("staging: 答卷 %1 改答案后写入考勤失败：%2")
                                   .arg(row.aid, result.reason);
                    }
                }

                // 答卷换人了：撤销旧学生由本条答卷写入的考勤，
                // 否则同一张答卷会同时计入两名学生。
                if (existing.studentId > 0 && existing.studentId != row.studentId) {
                    const QString revoked = revokeAnswerAttendance(existing, existing.studentId);
                    if (!revoked.isEmpty())
                        syncNotes << revoked;
                }
            }
            if (!syncNotes.isEmpty())
                row.message = syncNotes.join(QStringLiteral("；"));
            if (!m_repository.updateStagingAnswer(existing.id, row.person, row.studentNo,
                                                  row.studentId, row.status, row.note,
                                                  row.outcome, row.message, row.rawJson,
                                                  row.pushedAt, error))
                return false;
            qInfo().noquote() << QStringLiteral("staging: 答卷 %1 被修改，已原地更新（归档过=%2）")
                                     .arg(row.aid)
                                     .arg(wasArchived ? QStringLiteral("是") : QStringLiteral("否"));
            if (out) {
                StagingRow updated;
                QString readError;
                if (m_repository.stagingByAid(row.aid, &updated, &readError)) {
                    updated.outcome = QStringLiteral("updated");
                    *out = updated;
                    return true;
                }
            }
            row.id = existing.id;
            row.outcome = QStringLiteral("updated");
            if (out)
                *out = row;
            return true;
        }
    }

    if (!m_repository.insertStaging(row, &row.id, error))
        return false;

    m_repository.pruneStaging(300, nullptr);
    if (out)
        *out = row;
    return true;
}

bool StagingService::hasForeignCheckin(qint64 sessionId, qint64 studentId, qint64 stagingId,
                                       QString *ownerKey, QString *error) const
{
    QString queryError;
    const QString key =
        m_repository.latestAcceptedCheckinKeyFor(sessionId, studentId, &queryError);
    if (ownerKey)
        *ownerKey = key;
    if (!queryError.isEmpty()) {
        if (error)
            *error = queryError;
        // 查不到就按「没有别人的记录」处理：宁可重放一次幂等提交，也别卡住归档。
        return false;
    }
    if (key.isEmpty())
        return false;
    return !key.startsWith(QStringLiteral("wps-stage-%1").arg(stagingId));
}

QString StagingService::revokeAnswerAttendance(const StagingRow &staging, qint64 studentId)
{
    QString error;
    const QString key =
        m_repository.latestAcceptedCheckinKeyFor(staging.sessionId, studentId, &error);
    if (!error.isEmpty()) {
        qWarning().noquote() << QStringLiteral("staging: 撤销考勤前查询失败：") << error;
        return QStringLiteral("撤销旧学生考勤失败（查询出错）");
    }
    if (key.isEmpty())
        return {};  // 旧学生在这个场次本来就没有考勤，不用撤销

    // 只撤销「本条答卷」写进去的考勤：别的渠道（手动补签 / 地理签到）写的不动。
    if (!key.startsWith(QStringLiteral("wps-stage-%1").arg(staging.id))) {
        qWarning().noquote()
            << QStringLiteral("staging: 答卷 %1 的旧学生 %2 考勤来自其他来源（key=%3），未自动撤销")
                   .arg(staging.aid, staging.studentNo, key.left(24));
        return QStringLiteral("旧学生 %1 的考勤由其他渠道写入，未自动撤销").arg(staging.studentNo);
    }

    if (!m_repository.removeAttendance(staging.sessionId, studentId, &error)) {
        qWarning().noquote() << QStringLiteral("staging: 撤销旧学生考勤失败：") << error;
        return QStringLiteral("撤销旧学生考勤失败：%1").arg(error);
    }

    // 留痕：记一条拒绝事件说明「这条考勤因答卷改人而撤销」，便于申诉与审计
    CheckinEventRow event;
    event.channel = checkin::channelName(checkin::Channel::Wps);
    event.sessionId = staging.sessionId;
    event.studentId = studentId;
    event.status = staging.status;
    const QDateTime now = QDateTime::currentDateTime();
    event.occurredAt = now.toString(Qt::ISODate);
    event.receivedAt = event.occurredAt;
    event.confidence = 1.0;
    event.idempotencyKey = QStringLiteral("wps-stage-%1-revoke-%2")
                               .arg(staging.id)
                               .arg(staging.editCount + 1);
    event.result = checkin::outcomeName(checkin::Outcome::Rejected);
    event.reason = QStringLiteral("answer_reassigned");
    QJsonObject evidence;
    evidence.insert(QStringLiteral("source"), QStringLiteral("wps-staging-edit"));
    evidence.insert(QStringLiteral("stagedId"), QJsonValue(staging.id));
    evidence.insert(QStringLiteral("answerId"), staging.aid);
    evidence.insert(QStringLiteral("revokedStudentNo"), staging.studentNo);
    evidence.insert(QStringLiteral("note"), QStringLiteral("答卷改人，撤销旧学生考勤"));
    event.evidenceJson = QString::fromUtf8(QJsonDocument(evidence).toJson(QJsonDocument::Compact));
    QString insertError;
    if (!m_repository.insertCheckinEvent(event, &event.id, &insertError))
        qWarning().noquote() << QStringLiteral("staging: 写入撤销事件失败：") << insertError;

    qInfo().noquote() << QStringLiteral("staging: 答卷 %1 改人，已撤销学生 %2 在本次课的考勤")
                             .arg(staging.aid, staging.studentNo);
    return QStringLiteral("已撤销旧学生 %1 的考勤").arg(staging.studentNo);
}

int StagingService::archive(const QVector<qint64> &ids, qint64 sessionId,
                            const QString &actor, const QString &ip, QString *error,
                            QVector<ArchiveFailure> *failures, int *ignoredCount)
{
    if (failures)
        failures->clear();
    if (ignoredCount)
        *ignoredCount = 0;
    if (sessionId <= 0) {
        if (error)
            *error = QStringLiteral("请先指定要归档的场次");
        return 0;
    }

    QVector<StagingRow> staged;
    if (!m_repository.listStaging(300, true, &staged, error))
        return 0;

    int accepted = 0;
    int ignored = 0;
    QVector<qint64> handled;
    QVector<ArchiveFailure> failed;
    for (const StagingRow &row : staged) {
        if (!ids.isEmpty() && !ids.contains(row.id))
            continue;
        if (row.studentNo.isEmpty() || row.outcome == QLatin1String("unresolved"))
            continue;

        // 一场次一学生只记一次：已有接受过的签到就忽略多余提交。
        // 但同一条答卷被修改（幂等键前缀相同）时允许更新。
        QString lookupError;
        StudentRow student;
        if (m_repository.studentByNo(row.studentNo, &student, &lookupError)) {
            QString ownerKey;
            if (hasForeignCheckin(sessionId, student.id, row.id, &ownerKey, &lookupError)) {
                handled.append(row.id);
                ++ignored;
                m_repository.setStagingMessage(row.id, QString(), nullptr);
                qInfo().noquote()
                    << QStringLiteral("staging: 学生 %1 在该场次已签到，忽略重复记录 #%2")
                           .arg(row.studentNo).arg(row.id);
                continue;
            }
        }

        checkin::Request request;
        request.channel = checkin::Channel::Wps;
        request.sessionId = sessionId;
        request.studentNo = row.studentNo;
        request.status = row.status;
        request.note = row.note;   // 「备注/请假事由」直接落到考勤明细
        request.force = true;      // 归档天然晚于签到时刻，不该被时间窗挡住
        request.idempotencyKey = QStringLiteral("wps-stage-%1").arg(row.id);

        QJsonObject evidence;
        evidence.insert(QStringLiteral("source"), QStringLiteral("wps-staging"));
        evidence.insert(QStringLiteral("stagedId"), row.id);
        evidence.insert(QStringLiteral("person"), row.person);
        if (!row.note.isEmpty())
            evidence.insert(QStringLiteral("note"), row.note);
        request.evidence = evidence;

        const checkin::Result result = m_checkin.submit(request, actor, ip);
        if (result.outcome == checkin::Outcome::Rejected) {
            // 写库失败 / 场次已被删除 / 状态非法：绝不标记归档，
            // 否则记录会从待处理列表消失，而且界面上看不到任何原因。
            ArchiveFailure failure;
            failure.id = row.id;
            failure.studentNo = row.studentNo;
            failure.reason = result.reason;
            failure.message = result.message;
            failed.append(failure);
            m_repository.setStagingMessage(
                row.id, QStringLiteral("归档被拒绝：%1（%2）").arg(result.message, result.reason),
                nullptr);
            qWarning().noquote()
                << QStringLiteral("staging: 归档暂存 #%1（学号 %2）被拒绝：%3，已保留待处理")
                       .arg(row.id).arg(row.studentNo, result.reason);
            continue;
        }

        // Accepted 或 Duplicate（上次归档中途失败、这次重放命中幂等键）都算已落库
        handled.append(row.id);
        m_repository.setStagingMessage(row.id, QString(), nullptr);
        if (result.outcome == checkin::Outcome::Accepted)
            ++accepted;
    }

    if (!handled.isEmpty()) {
        QString markError;
        if (!m_repository.markStagingArchived(handled, sessionId, &markError)) {
            if (error)
                *error = markError;
            qWarning().noquote() << QStringLiteral("staging: 标记归档失败：") << markError;
        }
    }
    m_repository.pruneStaging(300, nullptr);
    if (failures)
        *failures = failed;
    if (ignoredCount)
        *ignoredCount = ignored;
    if (!failed.isEmpty()) {
        qWarning().noquote()
            << QStringLiteral("staging: 归档到场次 #%1 成功 %2 条 / 忽略 %3 条 / 失败 %4 条")
                   .arg(sessionId).arg(accepted).arg(ignored).arg(failed.size());
    }
    return accepted;
}

int StagingService::staleTtlMinutes() const
{
    // 「无归属（Free 表单 / 目标场次已删）」暂存记录的保留时长。
    // 默认 15 分钟：3 分钟太紧，老师还没来得及定向记录就没了。
    const int configured =
        m_repository.setting(QStringLiteral("wps.stagingTtlMinutes")).toInt();
    return configured > 0 ? configured : 15;
}

int StagingService::sweepAuto(QString *error)
{
    // 先清理「没有归档目标」的陈旧暂存（默认 15 分钟）：
    // Free 表单的记录如果没有被定向，留着也没法归档，按约定过期即删。
    const int purged =
        m_repository.deleteStaleFreeStaging(staleTtlMinutes(), nullptr);
    if (purged > 0) {
        qInfo().noquote() << QStringLiteral("staging: 清理无归属暂存 %1 条（TTL %2 分钟）")
                                 .arg(purged)
                                 .arg(staleTtlMinutes());
    }

    QVector<StagingRow> pending;
    if (!m_repository.listStaging(300, true, &pending, error) || pending.isEmpty())
        return 0;

    QDateTime latest;
    bool found = false;
    if (!m_repository.latestStagingPush(&latest, &found, error) || !found)
        return 0;

    const qint64 idleSeconds = latest.secsTo(QDateTime::currentDateTime());
    if (idleSeconds < static_cast<qint64>(idleMinutes()) * 60)
        return 0;

    const qint64 sessionId = resolveTargetSession(latest.date().toString(Qt::ISODate), error);
    if (sessionId <= 0)
        return 0;

    qInfo().noquote()
        << QStringLiteral("staging: 空闲 %1 分钟，自动归档 %2 条到场次 #%3")
               .arg(idleSeconds / 60)
               .arg(pending.size())
               .arg(sessionId);
    QVector<ArchiveFailure> failures;
    const int archived = archive({}, sessionId, QStringLiteral("auto-archiver"),
                                 QStringLiteral("local"), error, &failures);
    if (!failures.isEmpty()) {
        qWarning().noquote()
            << QStringLiteral("staging: 自动归档有 %1 条被拒绝，已保留待处理（首条 #%2：%3）")
                   .arg(failures.size())
                   .arg(failures.first().id)
                   .arg(failures.first().message);
    }
    return archived;
}

} // namespace ov
