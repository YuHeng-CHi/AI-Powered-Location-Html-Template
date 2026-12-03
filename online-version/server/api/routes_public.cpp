// ============================================================
// api/routes_public.cpp
// 职责：接口分组：public 相关端点（响应走协议 v2 包络）
// 接口：
//   GET /api/health
//   POST /api/auth/access
//   POST /api/auth/login
//   GET /api/auth/students
//   POST /api/auth/register
//   GET /api/auth/me
//   POST /api/auth/logout
//   POST /api/auth/password
//   GET /api/report
//   GET /api/report/sessions
//   GET /api/report/sessions/:id（单场明细：请假 + 特殊情况含备注）
//   GET /api/report/students
//   GET /api/export/sessions.csv
//   GET /api/export/students.csv
//   GET /api/export/report.csv
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#include <QCryptographicHash>
#include "routes.h"

#include "api_common.h"
#include "api_context.h"
#include "auth/password.h"
#include "auth/session.h"
#include "core/runtime.h"
#include "core/version.h"
#include "csv.h"
#include "db/database.h"
#include "db/repository.h"
#include "http/router.h"
#include "serialize.h"
#include "service/report_service.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QSet>
#include <QJsonArray>
#include <QList>

namespace ov {

namespace {

// ============================================================
// 登录限流：同 IP + 用户名 5 次失败 / 60 秒。
// 只在本文件使用，故放在匿名命名空间。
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

QString joinCsvLine(const QStringList &fields)
{
    QStringList escaped;
    escaped.reserve(fields.size());
    for (const QString &field : fields)
        escaped.append(escapeCsvField(field));
    return escaped.join(QLatin1Char(','));
}

QByteArray withBom(const QString &text)
{
    QByteArray bytes("\xEF\xBB\xBF");
    bytes += text.toUtf8();
    return bytes;
}

const QStringList &sessionCsvHeader()
{
    static const QStringList header = {
        QStringLiteral("日期"), QStringLiteral("课程"), QStringLiteral("应到"),
        QStringLiteral("实到"), QStringLiteral("迟到"), QStringLiteral("早退"),
        QStringLiteral("缺勤"), QStringLiteral("请假"), QStringLiteral("特殊情况"),
        QStringLiteral("出勤率(%)"),
    };
    return header;
}

const QStringList &studentCsvHeader()
{
    static const QStringList header = {
        QStringLiteral("学号"), QStringLiteral("姓名"), QStringLiteral("签到次数"),
        QStringLiteral("迟到次数"), QStringLiteral("出勤率(%)"), QStringLiteral("最长连续"),
        QStringLiteral("状态"),
    };
    return header;
}

QStringList sessionCsvRow(const QJsonObject &session)
{
    return {session.value(QStringLiteral("dateIso")).toString(),
            session.value(QStringLiteral("course")).toString(),
            QString::number(session.value(QStringLiteral("total")).toInt()),
            QString::number(session.value(QStringLiteral("present")).toInt()),
            QString::number(session.value(QStringLiteral("late")).toInt()),
            QString::number(session.value(QStringLiteral("early")).toInt()),
            QString::number(session.value(QStringLiteral("absent")).toInt()),
            QString::number(session.value(QStringLiteral("leave")).toInt()),
            QString::number(session.value(QStringLiteral("special")).toInt()),
            QString::number(session.value(QStringLiteral("rate")).toDouble(), 'f', 1)};
}

QStringList studentCsvRow(const QJsonObject &student)
{
    return {student.value(QStringLiteral("studentNo")).toString(),
            student.value(QStringLiteral("name")).toString(),
            QString::number(student.value(QStringLiteral("checkins")).toInt()),
            QString::number(student.value(QStringLiteral("late")).toInt()),
            QString::number(student.value(QStringLiteral("rate")).toDouble(), 'f', 1),
            QString::number(student.value(QStringLiteral("streak")).toInt()),
            student.value(QStringLiteral("status")).toString()};
}

} // namespace

void registerPublicRoutes(Router &router, ApiContext &ctx)
{
    const auto sessionManager = ctx.sessions;
    auto loginThrottle = std::make_shared<LoginThrottle>();

    // ---------------- 健康检查（公开） ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/health"), [](const HttpRequest &) {
        // 双形状：新协议 data 字段 + 旧字段平铺（平滑迁移期）
        QJsonObject data;
        data.insert(QStringLiteral("service"), QStringLiteral("class-checkin-online"));
        data.insert(QStringLiteral("version"), QString::fromLatin1(kAppVersion));
        data.insert(QStringLiteral("time"), auth::currentIsoString());
        data.insert(QStringLiteral("uptimeSeconds"),
                    QJsonValue(static_cast<double>(ServerRuntime::instance().uptimeSeconds())));

        QJsonObject payload = data;          // 旧字段平铺（向后兼容）
        payload.insert(QStringLiteral("data"), data);  // 新协议包络
        return jsonOk(payload);              // jsonOk 负责补 ok:true
    });

    // ---------------- 访问口令（公开） ----------------
    // 报告页对访客开放，但可以用口令保护；口令支持中文，存 setting site.accessCode
    const auto accessCodeOf = [](const ApiContext &ctx) {
        return ctx.repository->setting(QStringLiteral("site.accessCode")).trimmed();
    };
    const auto cookieValue = [](const HttpRequest &request, const QString &name) -> QString {
        const QString raw = request.header(QStringLiteral("cookie"));
        for (const QString &part : raw.split(QLatin1Char(';'))) {
            const QString item = part.trimmed();
            const int eq = item.indexOf(QLatin1Char('='));
            if (eq <= 0)
                continue;
            if (item.left(eq).trimmed().compare(name, Qt::CaseInsensitive) == 0)
                return item.mid(eq + 1).trimmed();
        }
        return {};
    };
    const auto accessGranted = [accessCodeOf, cookieValue](const ApiContext &ctx,
                                                           const HttpRequest &request) {
        const QString code = accessCodeOf(ctx);
        if (code.isEmpty())
            return true;
        const QString expected = QString::fromLatin1(QCryptographicHash::hash(code.toUtf8(), QCryptographicHash::Sha256).toHex());
        return cookieValue(request, QStringLiteral("ov_access")) == expected;
    };

    router.add(QStringLiteral("POST"), QStringLiteral("/api/auth/access"),
               [ctx, accessCodeOf](const HttpRequest &request) -> HttpResponse {
        QJsonObject body;
        HttpResponse parseError;
        if (!parseJsonObject(request, &body, &parseError))
            return parseError;
        const QString code = accessCodeOf(ctx);
        if (code.isEmpty()) {
            return jsonOk({{QStringLiteral("ok"), true},
                           {QStringLiteral("required"), false}});
        }
        const QString provided = body.value(QStringLiteral("code")).toString().trimmed();
        if (provided != code) {
            return HttpResponse::error(403, QStringLiteral("access_denied"),
                                       QStringLiteral("口令不正确"));
        }
        const QString token = QString::fromLatin1(QCryptographicHash::hash(code.toUtf8(), QCryptographicHash::Sha256).toHex());
        HttpResponse response = jsonOk({{QStringLiteral("ok"), true},
                                        {QStringLiteral("required"), true}});
        response.addHeader(QStringLiteral("Set-Cookie"),
                           QStringLiteral("ov_access=%1; Path=/; Max-Age=2592000; SameSite=Lax")
                               .arg(token));
        return response;
    });

    // ---------------- 登录（公开） ----------------
    router.add(QStringLiteral("POST"), QStringLiteral("/api/auth/login"),
               [sessionManager, loginThrottle](const HttpRequest &request) -> HttpResponse {
        QJsonObject body;
        HttpResponse parseError;
        if (!parseJsonObject(request, &body, &parseError))
            return parseError;

        const QJsonValue usernameValue = body.value(QStringLiteral("username"));
        const QJsonValue passwordValue = body.value(QStringLiteral("password"));
        if (usernameValue.isUndefined() || passwordValue.isUndefined())
            return badRequest(QStringLiteral("用户名和密码不能为空"));
        if (!usernameValue.isString() || !passwordValue.isString())
            return badRequest(QStringLiteral("用户名和密码必须是字符串"));

        const QString username = usernameValue.toString().trimmed();
        const QString password = passwordValue.toString();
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
            return internalError(QStringLiteral("更新最后登录时间失败"));

        QDateTime expiresAt;
        const QString token = sessionManager->createToken(
            *user, remember, request.header(QStringLiteral("user-agent")), clientIp, &expiresAt);
        if (token.isEmpty())
            return internalError(QStringLiteral("创建会话 token 失败"));

        auth::AuthUser loggedIn = *user;
        loggedIn.lastLoginAt = now;

        const int maxAge = auth::SessionManager::tokenLifetimeSeconds(remember);

        // 协议 v2 包络；Set-Cookie 仍挂在同一个响应对象上
        QJsonObject data;
        data.insert(QStringLiteral("token"), token);
        data.insert(QStringLiteral("expiresAt"), auth::toIsoString(expiresAt));
        data.insert(QStringLiteral("user"), api::toJson(loggedIn));

        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("data"), data);
        payload.insert(QStringLiteral("error"), QJsonValue::Null);

        HttpResponse response = HttpResponse::json(200, payload);
        // 同时下发 HttpOnly Cookie：下次打开页面不用再登录
        response.addHeader(QStringLiteral("Set-Cookie"), sessionCookie(token, maxAge));
        return response;
    });

    // ---------------- 可注册的学生名单（公开，仅未绑定） ----------------
    // 说明：注册页需要让学生"选择自己"，因此只暴露尚未绑定账号的学生，
    // 且只返回学号与姓名，不泄露其他字段。
    router.add(QStringLiteral("GET"), QStringLiteral("/api/auth/students"),
               [ctx](const HttpRequest &request) -> HttpResponse {
        QVector<StudentRow> students;
        QString dbError;
        if (!ctx.repository->listStudents(QString(), &students, &dbError))
            return internalError(dbError);

        QVector<UserRow> users;
        if (!ctx.repository->listUsers(&users, &dbError))
            return internalError(dbError);
        QSet<qint64> bound;
        for (const UserRow &user : users) {
            if (user.studentId > 0)
                bound.insert(user.studentId);
        }

        QJsonArray array;
        for (const StudentRow &student : students) {
            if (bound.contains(student.id))
                continue;
            QJsonObject item;
            item.insert(QStringLiteral("studentNo"), student.studentNo);
            item.insert(QStringLiteral("name"), student.name);
            array.append(item);
        }

        QJsonObject payload;
        payload.insert(QStringLiteral("students"), array);
        payload.insert(QStringLiteral("total"), array.size());
        return ov::ok(payload);
    });

    // ---------------- 注册（学生自助注册 + 绑定学生） ----------------
    router.add(QStringLiteral("POST"), QStringLiteral("/api/auth/register"),
               [ctx](const HttpRequest &request) -> HttpResponse {
        QJsonObject body;
        HttpResponse parseError;
        if (!parseJsonObject(request, &body, &parseError))
            return parseError;

        const QString username = body.value(QStringLiteral("username")).toString().trimmed();
        const QString password = body.value(QStringLiteral("password")).toString();
        const QString displayName = body.value(QStringLiteral("displayName")).toString().trimmed();
        const QString studentNo = body.value(QStringLiteral("studentNo")).toString().trimmed();
        const QString invite = body.value(QStringLiteral("inviteCode")).toString().trimmed();

        if (username.size() < 3 || username.size() > 32)
            return badRequest(QStringLiteral("用户名长度需在 3-32 位之间"));
        if (username.contains(QRegularExpression(QStringLiteral("[^A-Za-z0-9_.-]"))))
            return badRequest(QStringLiteral("用户名只能包含字母、数字、下划线、点和短横线"));
        if (password.size() < 8)
            return badRequest(QStringLiteral("密码至少 8 位"));
        if (studentNo.isEmpty())
            return badRequest(QStringLiteral("请选择要绑定的学生"));

        // 可选口令：管理员在设置里配置 class.inviteCode 后，注册需要邀请码
        const QString inviteCode = ctx.repository->setting(QStringLiteral("class.inviteCode"));
        if (!inviteCode.isEmpty() && invite != inviteCode)
            return HttpResponse::error(403, QStringLiteral("invalid_invite_code"),
                                       QStringLiteral("邀请码不正确，请向老师索取"));

        StudentRow student;
        QString dbError;
        if (!ctx.repository->studentByNo(studentNo, &student, &dbError))
            return badRequest(QStringLiteral("学号不存在：") + studentNo);

        // 一个学生只能绑定一个账号
        QVector<UserRow> users;
        if (!ctx.repository->listUsers(&users, &dbError))
            return internalError(dbError);
        for (const UserRow &user : users) {
            if (user.studentId == student.id)
                return conflictResponse(QStringLiteral("该学生已绑定账号：") + user.username);
        }

        UserRow created;
        created.username = username;
        created.displayName = displayName.isEmpty() ? student.name : displayName;
        created.role = QStringLiteral("student");
        created.studentId = student.id;

        qint64 newId = 0;
        if (!ctx.repository->createUser(created, password, &newId, &dbError))
            return conflictResponse(dbError);
        created.id = newId;

        // 注册即登录
        const auto authenticated = ctx.sessions->authenticate(username, password);
        if (!authenticated)
            return internalError(QStringLiteral("注册成功但自动登录失败，请手动登录"));

        const QString clientIp = request.peerAddress.isEmpty() ? QStringLiteral("unknown")
                                                               : request.peerAddress;
        QDateTime expiresAt;
        const QString token = ctx.sessions->createToken(*authenticated, true,
                                                        request.header(QStringLiteral("user-agent")),
                                                        clientIp, &expiresAt);
        if (token.isEmpty())
            return internalError(QStringLiteral("创建会话失败"));

        ApiCaller newCaller;
        newCaller.user = authenticated;
        recordAudit(ctx, request, newCaller, QStringLiteral("auth.register"),
                    QStringLiteral("注册并绑定学生 %1（%2）").arg(student.name, student.studentNo));

        // 协议 v2 包络；Set-Cookie 仍挂在同一个响应对象上
        QJsonObject data;
        data.insert(QStringLiteral("token"), token);
        data.insert(QStringLiteral("expiresAt"), auth::toIsoString(expiresAt));
        data.insert(QStringLiteral("user"), api::toJson(*authenticated));

        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("data"), data);
        payload.insert(QStringLiteral("error"), QJsonValue::Null);

        HttpResponse response = HttpResponse::json(200, payload);
        response.addHeader(QStringLiteral("Set-Cookie"),
                           sessionCookie(token, auth::SessionManager::tokenLifetimeSeconds(true)));
        return response;
    });

    // ---------------- 当前用户 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/auth/me"),
               [ctx](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(ctx, request);
        HttpResponse error;
        if (!requireAuth(caller, &error))
            return error;
        QJsonObject payload;
        payload.insert(QStringLiteral("user"), api::toJson(*caller.user));
        return ov::ok(payload);
    });

    // ---------------- 注销（幂等） ----------------
    router.add(QStringLiteral("POST"), QStringLiteral("/api/auth/logout"),
               [sessionManager](const HttpRequest &request) -> HttpResponse {
        QString token = request.bearerToken();
        if (token.isEmpty())
            token = request.cookie(QString::fromLatin1(kSessionCookie));
        if (!token.isEmpty())
            sessionManager->revokeToken(token);

        HttpResponse response = jsonOk();
        response.addHeader(QStringLiteral("Set-Cookie"), clearedSessionCookie());
        return response;
    });

    // ---------------- 修改自己的密码 ----------------
    router.add(QStringLiteral("POST"), QStringLiteral("/api/auth/password"),
               [ctx](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(ctx, request);
        HttpResponse error;
        if (!requireAuth(caller, &error))
            return error;
        if (!caller.isUser())
            return forbiddenResponse();

        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const QString oldPassword = body.value(QStringLiteral("oldPassword")).toString();
        const QString newPassword = body.value(QStringLiteral("newPassword")).toString();
        if (newPassword.size() < 8)
            return badRequest(QStringLiteral("新密码至少 8 位"));

        const std::optional<auth::AuthUser> verified =
            ctx.sessions->authenticate(caller.user->username, oldPassword);
        if (!verified)
            return HttpResponse::error(400, QStringLiteral("invalid_password"),
                                       QStringLiteral("原密码不正确"));

        QString dbError;
        if (!ctx.repository->setUserPassword(caller.user->id, newPassword, &dbError))
            return internalError(dbError);

        recordAudit(ctx, request, caller, QStringLiteral("auth.change_password"),
                    QStringLiteral("修改本人密码"));
        return jsonOk();
    });

    // ---------------- 报告主数据 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/report"),
               [ctx, accessGranted](const HttpRequest &request) -> HttpResponse {
        // 报告页对普通访客开放；设置了访问口令时先校验 cookie
        // 已登录用户（学生/管理员）不需要班级口令
        const ApiCaller caller = resolveCaller(ctx, request);
        if (!caller.isAuthenticated() && !accessGranted(ctx, request)) {
            return HttpResponse::error(403, QStringLiteral("access_required"),
                                       QStringLiteral("需要访问口令"));
        }

        QJsonObject payload;
        QString buildError;
        if (!ctx.report->build(&payload, &buildError))
            return internalError(QStringLiteral("构建报告失败：") + buildError);
        return HttpResponse::json(200, payload);
    });

    router.add(QStringLiteral("GET"), QStringLiteral("/api/report/sessions"),
               [ctx](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(ctx, request);
        HttpResponse error;
        if (!requireAuth(caller, &error))
            return error;
        const int limit = parseLimitParam(request, 30, 500);
        if (limit < 0)
            return badRequest(QStringLiteral("limit 参数无效（应为正整数）"));

        QJsonArray sessions;
        int total = 0;
        QString buildError;
        if (!ctx.report->sessions(limit, &sessions, &total, &buildError))
            return internalError(buildError);

        QJsonObject payload;
        payload.insert(QStringLiteral("total"), total);
        payload.insert(QStringLiteral("sessions"), sessions);
        return ov::ok(payload);
    });

    // 报告页「查看场次」下拉：取指定场次的请假名单与特殊情况（含备注）
    router.add(QStringLiteral("GET"), QStringLiteral("/api/report/sessions/:id"),
               [ctx](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(ctx, request);
        HttpResponse error;
        if (!requireAuth(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("场次 id 无效"));

        bool found = false;
        QJsonObject payload;
        QString buildError;
        if (!ctx.report->sessionDetail(id, &found, &payload, &buildError))
            return internalError(buildError);
        if (!found)
            return notFoundResponse(QStringLiteral("场次不存在"));
        return ov::ok(payload);
    });

    router.add(QStringLiteral("GET"), QStringLiteral("/api/report/students"),
               [ctx](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(ctx, request);
        HttpResponse error;
        if (!requireAuth(caller, &error))
            return error;
        const int limit = parseLimitParam(request, 200, 500);
        if (limit < 0)
            return badRequest(QStringLiteral("limit 参数无效（应为正整数）"));

        QJsonArray students;
        int total = 0;
        QString buildError;
        if (!ctx.report->students(limit, &students, &total, &buildError))
            return internalError(buildError);

        QJsonObject payload;
        payload.insert(QStringLiteral("total"), total);
        payload.insert(QStringLiteral("students"), students);
        return ov::ok(payload);
    });

    // ---------------- 导出（服务端生成） ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/export/sessions.csv"),
               [ctx](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(ctx, request);
        HttpResponse error;
        if (!requireAuth(caller, &error))
            return error;

        QJsonArray sessions;
        int total = 0;
        QString buildError;
        if (!ctx.report->sessions(0, &sessions, &total, &buildError))
            return internalError(buildError);

        QVector<QStringList> rows;
        rows.reserve(sessions.size());
        for (const QJsonValue &value : sessions)
            rows.append(sessionCsvRow(value.toObject()));

        return attachmentResponse(buildCsv(sessionCsvHeader(), rows),
                                  QStringLiteral("text/csv; charset=utf-8"),
                                  QStringLiteral("签到场次.csv"),
                                  QStringLiteral("sessions.csv"));
    });

    router.add(QStringLiteral("GET"), QStringLiteral("/api/export/students.csv"),
               [ctx](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(ctx, request);
        HttpResponse error;
        if (!requireAuth(caller, &error))
            return error;

        QJsonArray students;
        int total = 0;
        QString buildError;
        if (!ctx.report->students(0, &students, &total, &buildError))
            return internalError(buildError);

        QVector<QStringList> rows;
        rows.reserve(students.size());
        for (const QJsonValue &value : students)
            rows.append(studentCsvRow(value.toObject()));

        return attachmentResponse(buildCsv(studentCsvHeader(), rows),
                                  QStringLiteral("text/csv; charset=utf-8"),
                                  QStringLiteral("学生签到汇总.csv"),
                                  QStringLiteral("students.csv"));
    });

    router.add(QStringLiteral("GET"), QStringLiteral("/api/export/report.csv"),
               [ctx](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(ctx, request);
        HttpResponse error;
        if (!requireAuth(caller, &error))
            return error;

        QJsonObject report;
        QString buildError;
        if (!ctx.report->build(&report, &buildError))
            return internalError(buildError);

        QString text = joinCsvLine(sessionCsvHeader());
        for (const QJsonValue &value : report.value(QStringLiteral("sessions")).toArray()) {
            text += QStringLiteral("\r\n");
            text += joinCsvLine(sessionCsvRow(value.toObject()));
        }
        text += QStringLiteral("\r\n\r\n");
        text += joinCsvLine(studentCsvHeader());
        for (const QJsonValue &value : report.value(QStringLiteral("students")).toArray()) {
            text += QStringLiteral("\r\n");
            text += joinCsvLine(studentCsvRow(value.toObject()));
        }
        text += QStringLiteral("\r\n");

        const QJsonObject meta = report.value(QStringLiteral("meta")).toObject();
        const QString className = meta.value(QStringLiteral("className")).toString();
        const QString stamp = QDate::currentDate().toString(QStringLiteral("yyyyMMdd"));

        return attachmentResponse(withBom(text), QStringLiteral("text/csv; charset=utf-8"),
                                  QStringLiteral("签到汇总_%1_%2.csv").arg(className, stamp),
                                  QStringLiteral("report.csv"));
    });
}

} // namespace ov
