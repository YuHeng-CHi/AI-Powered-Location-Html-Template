// ============================================================
// service/staging_service.cpp
// 职责：暂存池用例：按 aid 幂等暂存、归档到场次、过期清理
// 约定：入参做校验，失败返回领域结果/错误信息，不抛异常跨越层
// ============================================================
#include "service/staging_service.h"

#include "db/repository.h"
#include "service/checkin_service.h"

#include <QDateTime>
#include <QJsonObject>
#include <QRegularExpression>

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
            // 已归档的要同步改考勤：用新幂等键重放一次（force 覆盖）
            if (wasArchived && !row.studentNo.isEmpty()) {
                checkin::Request request;
                request.channel = checkin::Channel::Wps;
                request.sessionId = existing.sessionId;
                request.studentNo = row.studentNo;
                request.status = row.status;
                request.force = true;
                request.idempotencyKey =
                    QStringLiteral("wps-stage-%1-edit-%2").arg(existing.id).arg(existing.editCount + 1);
                QJsonObject evidence;
                evidence.insert(QStringLiteral("source"), QStringLiteral("wps-staging-edit"));
                evidence.insert(QStringLiteral("stagedId"), existing.id);
                evidence.insert(QStringLiteral("person"), row.person);
                evidence.insert(QStringLiteral("edited"), true);
                request.evidence = evidence;
                m_checkin.submit(request, QStringLiteral("wps-edit"), QStringLiteral("webhook"));
            }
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

int StagingService::archive(const QVector<qint64> &ids, qint64 sessionId,
                            const QString &actor, const QString &ip, QString *error)
{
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
            const QString existingKey =
                m_repository.acceptedCheckinKeyFor(sessionId, student.id, &lookupError);
            if (!existingKey.isEmpty()) {
                const QString ownPrefix = QStringLiteral("wps-stage-%1").arg(row.id);
                if (!existingKey.startsWith(ownPrefix)) {
                    handled.append(row.id);
                    ++ignored;
                    qInfo().noquote()
                        << QStringLiteral("staging: 学生 %1 在该场次已签到，忽略重复记录 #%2")
                               .arg(row.studentNo).arg(row.id);
                    continue;
                }
            }
        }

        checkin::Request request;
        request.channel = checkin::Channel::Wps;
        request.sessionId = sessionId;
        request.studentNo = row.studentNo;
        request.status = row.status;
        request.force = true;  // 归档天然晚于签到时刻，不该被时间窗挡住
        request.idempotencyKey = QStringLiteral("wps-stage-%1").arg(row.id);

        QJsonObject evidence;
        evidence.insert(QStringLiteral("source"), QStringLiteral("wps-staging"));
        evidence.insert(QStringLiteral("stagedId"), row.id);
        evidence.insert(QStringLiteral("person"), row.person);
        if (!row.note.isEmpty())
            evidence.insert(QStringLiteral("note"), row.note);
        request.evidence = evidence;

        const checkin::Result result = m_checkin.submit(request, actor, ip);
        handled.append(row.id);
        if (result.outcome == checkin::Outcome::Accepted)
            ++accepted;
    }

    if (!handled.isEmpty())
        m_repository.markStagingArchived(handled, sessionId, error);
    m_repository.pruneStaging(300, nullptr);
    return accepted;
}

int StagingService::staleTtlMinutes() const
{
    const int configured =
        m_repository.setting(QStringLiteral("wps.stagingTtlMinutes")).toInt();
    return configured > 0 ? configured : 3;
}

int StagingService::sweepAuto(QString *error)
{
    // 先清理「没有归档目标」的陈旧暂存（默认 3 分钟）：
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
    return archive({}, sessionId, QStringLiteral("auto-archiver"), QStringLiteral("local"), error);
}

} // namespace ov
