#include "api.h"

#include "auth/password.h"
#include "auth/session.h"
#include "db/database.h"
#include "http/http_types.h"
#include "http/router.h"

#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QList>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QString>
#include <QStringLiteral>
#include <QVariant>
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>

namespace {

using namespace ov;

// ============================================================
// 通用工具
// ============================================================

/// "2026-11-27" → "11/27"（报告里展示用的场次号）。
QString displayDate(const QString &isoDate)
{
    const QDate date = QDate::fromString(isoDate, Qt::ISODate);
    if (!date.isValid())
        return isoDate;
    return QStringLiteral("%1/%2").arg(date.month()).arg(date.day());
}

double roundOne(double value)
{
    return std::round(value * 10.0) / 10.0;
}

QString statusForRate(double rate)
{
    if (rate >= 90.0)
        return QStringLiteral("ok");
    if (rate >= 65.0)
        return QStringLiteral("warn");
    return QStringLiteral("bad");
}

HttpResponse unauthorizedResponse()
{
    return HttpResponse::error(401, QStringLiteral("unauthorized"),
                               QStringLiteral("登录已失效，请重新登录"));
}

HttpResponse badRequest(const QString &message)
{
    return HttpResponse::error(400, QStringLiteral("bad_request"), message);
}

HttpResponse internalError()
{
    return HttpResponse::error(500, QStringLiteral("internal_error"),
                               QStringLiteral("服务器内部错误，请稍后再试"));
}

QJsonObject userJson(const auth::AuthUser &user)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(user.id));
    object.insert(QStringLiteral("username"), user.username);
    object.insert(QStringLiteral("displayName"), user.displayName);
    object.insert(QStringLiteral("role"), user.role);
    object.insert(QStringLiteral("lastLoginAt"), user.lastLoginAt);
    return object;
}

// ============================================================
// 登录限流：同 IP + 用户名 5 次失败 / 60 秒
// ============================================================

class LoginThrottle
{
public:
    bool isBlocked(const QString &key)
    {
        prune(key);
        const auto it = m_failures.constFind(key);
        return it != m_failures.constEnd() && it.value().size() >= kMaxFailures;
    }

    void recordFailure(const QString &key)
    {
        prune(key);
        m_failures[key].append(QDateTime::currentMSecsSinceEpoch());
    }

    void clearFailures(const QString &key) { m_failures.remove(key); }

private:
    static constexpr int kMaxFailures = 5;
    static constexpr qint64 kWindowMs = 60 * 1000;

    void prune(const QString &key)
    {
        auto it = m_failures.find(key);
        if (it == m_failures.end())
            return;
        const qint64 cutoff = QDateTime::currentMSecsSinceEpoch() - kWindowMs;
        QList<qint64> &attempts = it.value();
        while (!attempts.isEmpty() && attempts.first() <= cutoff)
            attempts.removeFirst();
        if (attempts.isEmpty())
            m_failures.erase(it);
    }

    QHash<QString, QList<qint64>> m_failures;
};

// ============================================================
// 报告数据（全部通过 SQL 聚合得出）
// ============================================================

QString sessionSelectSql()
{
    return QStringLiteral(
        "SELECT id, date, course, total, present, late, early, absent, leave_count, "
        "rate, avg_time, weekday, realtime FROM checkin_sessions");
}

QJsonObject sessionJson(const QSqlQuery &query)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), QJsonValue(query.value(0).toLongLong()));
    object.insert(QStringLiteral("date"), displayDate(query.value(1).toString()));
    object.insert(QStringLiteral("course"), query.value(2).toString());
    object.insert(QStringLiteral("total"), query.value(3).toInt());
    object.insert(QStringLiteral("present"), query.value(4).toInt());
    object.insert(QStringLiteral("late"), query.value(5).toInt());
    object.insert(QStringLiteral("early"), query.value(6).toInt());
    object.insert(QStringLiteral("absent"), query.value(7).toInt());
    object.insert(QStringLiteral("leave"), query.value(8).toInt());
    object.insert(QStringLiteral("rate"), roundOne(query.value(9).toDouble()));
    object.insert(QStringLiteral("avgTime"), query.value(10).toString());
    object.insert(QStringLiteral("weekday"), query.value(11).toInt());
    object.insert(QStringLiteral("realtime"), query.value(12).toInt() != 0);
    return object;
}

bool loadCounts(QSqlDatabase database, int *totalSessions, int *totalStudents, QString *error)
{
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("SELECT COUNT(*) FROM checkin_sessions")) || !query.next()) {
        if (error)
            *error = query.lastError().text();
        return false;
    }
    *totalSessions = query.value(0).toInt();
    if (!query.exec(QStringLiteral("SELECT COUNT(*) FROM students")) || !query.next()) {
        if (error)
            *error = query.lastError().text();
        return false;
    }
    *totalStudents = query.value(0).toInt();
    return true;
}

/// sessions 按日期升序；limit <= 0 表示全部。
bool loadSessions(QSqlDatabase database, int limit, QJsonArray *out, QString *error)
{
    QString sql = sessionSelectSql() + QStringLiteral(" ORDER BY date ASC, id ASC");
    if (limit > 0)
        sql += QStringLiteral(" LIMIT ?");

    QSqlQuery query(database);
    if (!query.prepare(sql)) {
        if (error)
            *error = query.lastError().text();
        return false;
    }
    if (limit > 0)
        query.addBindValue(limit);
    if (!query.exec()) {
        if (error)
            *error = query.lastError().text();
        return false;
    }

    QJsonArray array;
    while (query.next())
        array.append(sessionJson(query));
    if (out)
        *out = array;
    return true;
}

/// students：checkins 降序、学号升序；streak 为截至最近场连续到场/迟到/早退的场数。
bool loadStudents(QSqlDatabase database, int totalSessions, int limit, QJsonArray *out,
                  QString *error)
{
    QString sql = QStringLiteral(
        "SELECT st.id, st.student_no, st.name, "
        "  COALESCE(SUM(CASE WHEN a.status IN ('present', 'late', 'early') THEN 1 ELSE 0 END), 0) "
        "    AS checkins, "
        "  COALESCE(SUM(CASE WHEN a.status = 'late' THEN 1 ELSE 0 END), 0) AS late_count, "
        "  (SELECT COUNT(*) FROM attendance_records a2 "
        "     WHERE a2.student_id = st.id "
        "       AND a2.session_id > COALESCE(("
        "           SELECT MAX(a3.session_id) FROM attendance_records a3 "
        "            WHERE a3.student_id = st.id "
        "              AND a3.status IN ('absent', 'leave')), 0)) AS streak, "
        "  (SELECT a4.status FROM attendance_records a4 "
        "     JOIN checkin_sessions cs ON cs.id = a4.session_id "
        "    WHERE a4.student_id = st.id "
        "    ORDER BY cs.date DESC, cs.id DESC LIMIT 1) AS latest_status "
        "FROM students st "
        "LEFT JOIN attendance_records a ON a.student_id = st.id "
        "GROUP BY st.id, st.student_no, st.name "
        "ORDER BY checkins DESC, st.student_no ASC");
    if (limit > 0)
        sql += QStringLiteral(" LIMIT ?");

    QSqlQuery query(database);
    if (!query.prepare(sql)) {
        if (error)
            *error = query.lastError().text();
        return false;
    }
    if (limit > 0)
        query.addBindValue(limit);
    if (!query.exec()) {
        if (error)
            *error = query.lastError().text();
        return false;
    }

    QJsonArray array;
    while (query.next()) {
        const int checkins = query.value(3).toInt();
        const double rate = totalSessions > 0 ? roundOne(checkins * 100.0 / totalSessions) : 0.0;
        QJsonObject object;
        object.insert(QStringLiteral("id"), QJsonValue(query.value(0).toLongLong()));
        object.insert(QStringLiteral("studentNo"), query.value(1).toString());
        object.insert(QStringLiteral("name"), query.value(2).toString());
        object.insert(QStringLiteral("checkins"), checkins);
        object.insert(QStringLiteral("late"), query.value(4).toInt());
        object.insert(QStringLiteral("rate"), rate);
        object.insert(QStringLiteral("streak"), query.value(5).toInt());
        object.insert(QStringLiteral("status"), statusForRate(rate));
        object.insert(QStringLiteral("onLeave"),
                      query.value(6).toString() == QLatin1String("leave"));
        array.append(object);
    }
    if (out)
        *out = array;
    return true;
}

/// latest：最后一场 + 到场座位 + 请假名单。
bool loadLatest(QSqlDatabase database, QJsonObject *out, QString *error)
{
    const QString sql = sessionSelectSql()
        + QStringLiteral(" ORDER BY date DESC, id DESC LIMIT 1");
    QSqlQuery query(database);
    if (!query.exec(sql)) {
        if (error)
            *error = query.lastError().text();
        return false;
    }

    QJsonObject latest;
    if (query.next()) {
        const QJsonObject session = sessionJson(query);
        const qint64 sessionId = query.value(0).toLongLong();
        latest.insert(QStringLiteral("session"), session);

        QJsonArray seats;
        QSqlQuery seatQuery(database);
        seatQuery.prepare(QStringLiteral(
            "SELECT st.name, ss.col, ss.row, ss.note "
            "FROM session_seats ss JOIN students st ON st.id = ss.student_id "
            "WHERE ss.session_id = ? ORDER BY ss.id ASC"));
        seatQuery.addBindValue(sessionId);
        if (!seatQuery.exec()) {
            if (error)
                *error = seatQuery.lastError().text();
            return false;
        }
        while (seatQuery.next()) {
            QJsonObject seat;
            seat.insert(QStringLiteral("name"), seatQuery.value(0).toString());
            seat.insert(QStringLiteral("col"), seatQuery.value(1).toInt());
            seat.insert(QStringLiteral("row"), seatQuery.value(2).toInt());
            const QVariant note = seatQuery.value(3);
            if (note.isNull() || note.toString().isEmpty())
                seat.insert(QStringLiteral("note"), QJsonValue(QJsonValue::Null));
            else
                seat.insert(QStringLiteral("note"), note.toString());
            seats.append(seat);
        }
        latest.insert(QStringLiteral("seats"), seats);

        QJsonArray leaveNames;
        QSqlQuery leaveQuery(database);
        leaveQuery.prepare(QStringLiteral(
            "SELECT st.name FROM attendance_records a "
            "JOIN students st ON st.id = a.student_id "
            "WHERE a.session_id = ? AND a.status = 'leave' ORDER BY st.student_no ASC"));
        leaveQuery.addBindValue(sessionId);
        if (!leaveQuery.exec()) {
            if (error)
                *error = leaveQuery.lastError().text();
            return false;
        }
        while (leaveQuery.next())
            leaveNames.append(leaveQuery.value(0).toString());
        latest.insert(QStringLiteral("leaveNames"), leaveNames);

        latest.insert(QStringLiteral("rows"), 6);
        QJsonArray cols;
        cols.append(QStringLiteral("左侧"));
        cols.append(QStringLiteral("中左"));
        cols.append(QStringLiteral("中右"));
        cols.append(QStringLiteral("右侧"));
        latest.insert(QStringLiteral("cols"), cols);
        latest.insert(QStringLiteral("timeLabel"), QStringLiteral("早八 · 08:00 接龙"));
    }
    if (out)
        *out = latest;
    return true;
}

QString loadTeacherName(QSqlDatabase database)
{
    QSqlQuery query(database);
    if (query.exec(QStringLiteral(
            "SELECT display_name FROM users WHERE role = 'teacher' ORDER BY id ASC LIMIT 1"))
        && query.next()) {
        const QString name = query.value(0).toString();
        if (!name.isEmpty())
            return name;
    }
    return QStringLiteral("王老师");
}

bool buildReport(QSqlDatabase database, QJsonObject *out, QString *error)
{
    int totalSessions = 0;
    int totalStudents = 0;
    if (!loadCounts(database, &totalSessions, &totalStudents, error))
        return false;

    QJsonArray sessions;
    if (!loadSessions(database, 0, &sessions, error))
        return false;
    QJsonArray students;
    if (!loadStudents(database, totalSessions, 0, &students, error))
        return false;
    QJsonObject latest;
    if (!loadLatest(database, &latest, error))
        return false;

    QString firstDate;
    QString lastDate;
    if (!sessions.isEmpty()) {
        firstDate = sessions.first().toObject().value(QStringLiteral("date")).toString();
        lastDate = sessions.last().toObject().value(QStringLiteral("date")).toString();
    }

    QJsonObject meta;
    meta.insert(QStringLiteral("className"), QStringLiteral("早八线代班"));
    meta.insert(QStringLiteral("teacher"), loadTeacherName(database));
    meta.insert(QStringLiteral("period"), QStringLiteral("%1 ~ %2").arg(firstDate, lastDate));
    meta.insert(QStringLiteral("totalSessions"), totalSessions);
    meta.insert(QStringLiteral("totalStudents"), totalStudents);
    meta.insert(QStringLiteral("generatedAt"), auth::currentIsoString());

    out->insert(QStringLiteral("meta"), meta);
    out->insert(QStringLiteral("sessions"), sessions);
    out->insert(QStringLiteral("students"), students);
    out->insert(QStringLiteral("latest"), latest);
    return true;
}

/// 解析 ?limit=：缺省用 defaultLimit，1..200，超出上限截断；非法返回 false。
bool parseLimit(const QString &rawValue, int defaultLimit, int *out)
{
    if (rawValue.isEmpty()) {
        *out = defaultLimit;
        return true;
    }
    bool ok = false;
    const int value = rawValue.toInt(&ok);
    if (!ok || value <= 0)
        return false;
    *out = std::min(value, 200);
    return true;
}

} // namespace

namespace ov {

void installApiRoutes(Router &router, Database &database)
{
    auto sessionManager = std::make_shared<auth::SessionManager>(database);
    auto loginThrottle = std::make_shared<LoginThrottle>();

    // ---- GET /api/health（公开） ----
    router.add(QStringLiteral("GET"), QStringLiteral("/api/health"), [](const HttpRequest &) {
        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("service"), QStringLiteral("class-checkin-online"));
        payload.insert(QStringLiteral("version"), QStringLiteral("1.0.0"));
        payload.insert(QStringLiteral("time"), auth::currentIsoString());
        return HttpResponse::json(200, payload);
    });

    // ---- POST /api/auth/login（公开） ----
    router.add(QStringLiteral("POST"), QStringLiteral("/api/auth/login"),
               [sessionManager, loginThrottle](const HttpRequest &request) -> HttpResponse {
        QJsonParseError parseError{};
        const QJsonDocument document = QJsonDocument::fromJson(request.body, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject())
            return badRequest(QStringLiteral("请求体必须是合法的 JSON 对象"));

        const QJsonObject body = document.object();
        const QJsonValue usernameValue = body.value(QStringLiteral("username"));
        const QJsonValue passwordValue = body.value(QStringLiteral("password"));
        if (usernameValue.isUndefined() || passwordValue.isUndefined())
            return badRequest(QStringLiteral("用户名和密码不能为空"));
        if (!usernameValue.isString() || !passwordValue.isString())
            return badRequest(QStringLiteral("用户名和密码必须是字符串"));

        const QString username = usernameValue.toString().trimmed();
        const QString password = passwordValue.toString().trimmed();
        if (username.isEmpty() || password.isEmpty())
            return badRequest(QStringLiteral("用户名和密码不能为空"));
        if (username.size() > 64 || password.size() > 128)
            return badRequest(QStringLiteral("用户名或密码长度超出限制"));

        bool remember = true;
        const QJsonValue rememberValue = body.value(QStringLiteral("remember"));
        if (!rememberValue.isUndefined()) {
            if (!rememberValue.isBool())
                return badRequest(QStringLiteral("remember 字段必须为布尔值"));
            remember = rememberValue.toBool();
        }

        const QString clientIp = request.peerAddress.isEmpty()
            ? QStringLiteral("unknown")
            : request.peerAddress;
        const QString throttleKey = clientIp + QLatin1Char('|') + username.toLower();
        if (loginThrottle->isBlocked(throttleKey)) {
            return HttpResponse::error(429, QStringLiteral("too_many_attempts"),
                                       QStringLiteral("登录失败次数过多，请 1 分钟后再试"));
        }

        const std::optional<auth::AuthUser> user = sessionManager->authenticate(username, password);
        if (!user) {
            loginThrottle->recordFailure(throttleKey);
            return HttpResponse::error(401, QStringLiteral("invalid_credentials"),
                                       QStringLiteral("用户名或密码错误"));
        }
        loginThrottle->clearFailures(throttleKey);

        const QString now = auth::currentIsoString();
        if (!sessionManager->touchLastLogin(user->id, now))
            return internalError();

        QDateTime expiresAt;
        const QString token = sessionManager->createToken(
            *user, remember, request.header(QStringLiteral("user-agent")),
            clientIp, &expiresAt);
        if (token.isEmpty())
            return internalError();

        auth::AuthUser loggedIn = *user;
        loggedIn.lastLoginAt = now;

        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("token"), token);
        payload.insert(QStringLiteral("expiresAt"), auth::toIsoString(expiresAt));
        payload.insert(QStringLiteral("user"), userJson(loggedIn));
        return HttpResponse::json(200, payload);
    });

    // ---- GET /api/auth/me（鉴权） ----
    router.add(QStringLiteral("GET"), QStringLiteral("/api/auth/me"),
               [sessionManager](const HttpRequest &request) -> HttpResponse {
        const std::optional<auth::AuthUser> user =
            sessionManager->userForToken(request.bearerToken());
        if (!user)
            return unauthorizedResponse();
        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("user"), userJson(*user));
        return HttpResponse::json(200, payload);
    });

    // ---- POST /api/auth/logout（鉴权，幂等） ----
    router.add(QStringLiteral("POST"), QStringLiteral("/api/auth/logout"),
               [sessionManager](const HttpRequest &request) -> HttpResponse {
        const QString token = request.bearerToken();
        if (!token.isEmpty())
            sessionManager->revokeToken(token);
        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        return HttpResponse::json(200, payload);
    });

    // ---- GET /api/report（鉴权，前端主数据） ----
    router.add(QStringLiteral("GET"), QStringLiteral("/api/report"),
               [sessionManager, &database](const HttpRequest &request) -> HttpResponse {
        if (!sessionManager->userForToken(request.bearerToken()))
            return unauthorizedResponse();
        QJsonObject report;
        QString error;
        if (!buildReport(database.connection(), &report, &error)) {
            qWarning() << "api: failed to build report:" << error;
            return internalError();
        }
        return HttpResponse::json(200, report);
    });

    // ---- GET /api/report/sessions?limit=N（鉴权） ----
    router.add(QStringLiteral("GET"), QStringLiteral("/api/report/sessions"),
               [sessionManager, &database](const HttpRequest &request) -> HttpResponse {
        if (!sessionManager->userForToken(request.bearerToken()))
            return unauthorizedResponse();
        int limit = 30;
        if (!parseLimit(request.queryValue(QStringLiteral("limit")), 30, &limit))
            return badRequest(QStringLiteral("limit 参数无效（应为 1-200 的整数）"));

        int totalSessions = 0;
        int totalStudents = 0;
        QString error;
        if (!loadCounts(database.connection(), &totalSessions, &totalStudents, &error)) {
            qWarning() << "api: failed to load counts:" << error;
            return internalError();
        }
        QJsonArray sessions;
        if (!loadSessions(database.connection(), limit, &sessions, &error)) {
            qWarning() << "api: failed to load sessions:" << error;
            return internalError();
        }
        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("total"), totalSessions);
        payload.insert(QStringLiteral("sessions"), sessions);
        return HttpResponse::json(200, payload);
    });

    // ---- GET /api/report/students?limit=N（鉴权） ----
    router.add(QStringLiteral("GET"), QStringLiteral("/api/report/students"),
               [sessionManager, &database](const HttpRequest &request) -> HttpResponse {
        if (!sessionManager->userForToken(request.bearerToken()))
            return unauthorizedResponse();
        int limit = 28;
        if (!parseLimit(request.queryValue(QStringLiteral("limit")), 28, &limit))
            return badRequest(QStringLiteral("limit 参数无效（应为 1-200 的整数）"));

        int totalSessions = 0;
        int totalStudents = 0;
        QString error;
        if (!loadCounts(database.connection(), &totalSessions, &totalStudents, &error)) {
            qWarning() << "api: failed to load counts:" << error;
            return internalError();
        }
        QJsonArray students;
        if (!loadStudents(database.connection(), totalSessions, limit, &students, &error)) {
            qWarning() << "api: failed to load students:" << error;
            return internalError();
        }
        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("total"), totalStudents);
        payload.insert(QStringLiteral("students"), students);
        return HttpResponse::json(200, payload);
    });
}

} // namespace ov
