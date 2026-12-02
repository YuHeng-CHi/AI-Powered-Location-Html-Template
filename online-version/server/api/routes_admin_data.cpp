// ============================================================
// api/routes_admin_data.cpp
// 职责：接口分组：admin_data 相关端点（响应走协议 v2 包络）
// 接口：
//   GET /api/admin/students
//   POST /api/admin/students
//   PATCH /api/admin/students/:id
//   DELETE /api/admin/students/:id
//   GET /api/admin/sessions
//   POST /api/admin/sessions
//   PATCH /api/admin/sessions/:id
//   DELETE /api/admin/sessions/:id
//   GET /api/admin/sessions/:id/attendance
//   PUT /api/admin/sessions/:id/attendance
//   GET /api/admin/sessions/:id/seats
//   PUT /api/admin/sessions/:id/seats
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#include "routes.h"

#include "api_common.h"
#include "api_context.h"
#include "db/repository.h"
#include "http/router.h"
#include "serialize.h"

#include <QJsonArray>
#include <QJsonObject>

namespace ov {

// ============================================================
// 后台数据接口：学生 / 场次 / 考勤 / 座位。
// 每个 handler 的固定顺序：鉴权 → 解析 → 校验 → service/repository → 审计 → 序列化。
// ============================================================

void registerAdminDataRoutes(Router &router, ApiContext &context)
{
    // ---------------- 学生 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/students"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        QVector<StudentRow> rows;
        QString dbError;
        if (!context.repository->listStudents(request.queryValue(QStringLiteral("q")), &rows,
                                              &dbError)) {
            return internalError(dbError);
        }

        QJsonArray array;
        for (const StudentRow &row : rows)
            array.append(api::toJson(row));

        QJsonObject payload;
        payload.insert(QStringLiteral("students"), array);
        payload.insert(QStringLiteral("total"), array.size());
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/students"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        StudentRow row;
        row.studentNo = body.value(QStringLiteral("studentNo")).toString();
        row.name = body.value(QStringLiteral("name")).toString();

        QString dbError;
        qint64 newId = 0;
        if (!context.repository->createStudent(row, &newId, &dbError))
            return conflictResponse(dbError);

        recordAudit(context, request, caller, QStringLiteral("student.create"),
                    QStringLiteral("新增学生 %1（%2）").arg(row.name, row.studentNo));

        row.id = newId;
        QJsonObject payload;
        payload.insert(QStringLiteral("student"), api::toJson(row));
        return ov::ok(payload);
    });

    router.add(QStringLiteral("PATCH"), QStringLiteral("/api/admin/students/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("学生 id 无效"));
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        StudentRow row;
        QString dbError;
        if (!context.repository->studentById(id, &row, &dbError))
            return notFoundResponse(QStringLiteral("学生不存在"));

        if (body.value(QStringLiteral("studentNo")).isString())
            row.studentNo = body.value(QStringLiteral("studentNo")).toString();
        if (body.value(QStringLiteral("name")).isString())
            row.name = body.value(QStringLiteral("name")).toString();

        if (!context.repository->updateStudent(row, &dbError))
            return conflictResponse(dbError);

        recordAudit(context, request, caller, QStringLiteral("student.update"),
                    QStringLiteral("修改学生 #%1 → %2（%3）")
                        .arg(QString::number(id), row.name, row.studentNo));

        QJsonObject payload;
        payload.insert(QStringLiteral("student"), api::toJson(row));
        return ov::ok(payload);
    });

    router.add(QStringLiteral("DELETE"), QStringLiteral("/api/admin/students/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("学生 id 无效"));

        StudentRow row;
        QString dbError;
        if (!context.repository->studentById(id, &row, &dbError))
            return notFoundResponse(QStringLiteral("学生不存在"));
        if (!context.repository->deleteStudent(id, &dbError))
            return internalError(dbError);

        recordAudit(context, request, caller, QStringLiteral("student.delete"),
                    QStringLiteral("删除学生 %1（%2）").arg(row.name, row.studentNo));
        return jsonOk();
    });

    // ---------------- 场次 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/sessions"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;

        const int limit = parseLimitParam(request, 100, 500);
        if (limit < 0)
            return badRequest(QStringLiteral("limit 参数无效"));
        const int offset = parseOffsetParam(request);

        QVector<SessionRow> rows;
        int total = 0;
        QString dbError;
        if (!context.repository->listSessions(limit, offset, &rows, &total, &dbError))
            return internalError(dbError);

        QJsonArray array;
        for (const SessionRow &row : rows)
            array.append(api::toJson(row));

        QJsonObject payload;
        payload.insert(QStringLiteral("sessions"), array);
        payload.insert(QStringLiteral("total"), total);
        payload.insert(QStringLiteral("limit"), limit);
        payload.insert(QStringLiteral("offset"), offset);
        return ov::ok(payload);
    });

    router.add(QStringLiteral("POST"), QStringLiteral("/api/admin/sessions"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        SessionRow created;
        QString dbError;
        const QString seedStatus =
            body.value(QStringLiteral("defaultStatus")).toString(
                context.repository->setting(QStringLiteral("session.defaultStatus"),
                                            QStringLiteral("present")));
        if (!context.repository->createSession(body.value(QStringLiteral("date")).toString().trimmed(),
                                               body.value(QStringLiteral("course")).toString().trimmed(),
                                               body.value(QStringLiteral("avgTime")).toString().trimmed(),
                                               seedStatus, &created, &dbError)) {
            return conflictResponse(dbError);
        }

        recordAudit(context, request, caller, QStringLiteral("session.create"),
                    QStringLiteral("新建场次 %1 %2").arg(created.date, created.course));

        QJsonObject payload;
        payload.insert(QStringLiteral("session"), api::toJson(created));
        return ov::ok(payload);
    });

    router.add(QStringLiteral("PATCH"), QStringLiteral("/api/admin/sessions/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("场次 id 无效"));
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        SessionRow row;
        QString dbError;
        if (!context.repository->sessionById(id, &row, &dbError))
            return notFoundResponse(QStringLiteral("场次不存在"));

        if (body.value(QStringLiteral("date")).isString())
            row.date = body.value(QStringLiteral("date")).toString();
        if (body.value(QStringLiteral("course")).isString())
            row.course = body.value(QStringLiteral("course")).toString();
        if (body.value(QStringLiteral("avgTime")).isString())
            row.avgTime = body.value(QStringLiteral("avgTime")).toString();
        if (body.value(QStringLiteral("realtime")).isBool())
            row.realtime = body.value(QStringLiteral("realtime")).toBool();
        // v2.1：签到时间窗与教室（地理签到依赖）
        if (body.value(QStringLiteral("windowStart")).isString())
            row.windowStart = body.value(QStringLiteral("windowStart")).toString();
        if (body.value(QStringLiteral("windowEnd")).isString())
            row.windowEnd = body.value(QStringLiteral("windowEnd")).toString();
        if (body.value(QStringLiteral("classroomId")).isDouble())
            row.classroomId = static_cast<qint64>(
                body.value(QStringLiteral("classroomId")).toDouble());

        if (!context.repository->updateSession(row, &dbError))
            return conflictResponse(dbError);

        recordAudit(context, request, caller, QStringLiteral("session.update"),
                    QStringLiteral("修改场次 #%1 → %2 %3")
                        .arg(QString::number(id), row.date, row.course));

        QJsonObject payload;
        payload.insert(QStringLiteral("session"), api::toJson(row));
        return ov::ok(payload);
    });

    router.add(QStringLiteral("DELETE"), QStringLiteral("/api/admin/sessions/:id"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("场次 id 无效"));

        SessionRow row;
        QString dbError;
        if (!context.repository->sessionById(id, &row, &dbError))
            return notFoundResponse(QStringLiteral("场次不存在"));
        if (!context.repository->deleteSession(id, &dbError))
            return internalError(dbError);

        recordAudit(context, request, caller, QStringLiteral("session.delete"),
                    QStringLiteral("删除场次 %1 %2").arg(row.date, row.course));
        return jsonOk();
    });

    // ---------------- 考勤明细 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/sessions/:id/attendance"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("场次 id 无效"));

        SessionRow session;
        QString dbError;
        if (!context.repository->sessionById(id, &session, &dbError))
            return notFoundResponse(QStringLiteral("场次不存在"));

        QVector<AttendanceRow> rows;
        if (!context.repository->attendanceForSession(id, &rows, &dbError))
            return internalError(dbError);

        QJsonArray records;
        for (const AttendanceRow &row : rows) {
            QJsonObject record;
            record.insert(QStringLiteral("studentId"), QJsonValue(row.studentId));
            record.insert(QStringLiteral("studentNo"), row.studentNo);
            record.insert(QStringLiteral("name"), row.name);
            record.insert(QStringLiteral("status"), row.status);
            record.insert(QStringLiteral("note"), row.note);
            records.append(record);
        }

        QJsonObject payload;
        payload.insert(QStringLiteral("session"), api::toJson(session));
        payload.insert(QStringLiteral("records"), records);
        return ov::ok(payload);
    });

    router.add(QStringLiteral("PUT"), QStringLiteral("/api/admin/sessions/:id/attendance"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("场次 id 无效"));
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const QJsonValue recordsValue = body.value(QStringLiteral("records"));
        if (!recordsValue.isArray() || recordsValue.toArray().isEmpty())
            return badRequest(QStringLiteral("records 必须是非空数组"));

        QVector<QPair<qint64, QString>> updates;
        const QJsonArray records = recordsValue.toArray();
        updates.reserve(records.size());
        for (const QJsonValue &value : records) {
            if (!value.isObject())
                return badRequest(QStringLiteral("records 元素必须是对象"));
            const QJsonObject record = value.toObject();
            const qint64 studentId = static_cast<qint64>(
                record.value(QStringLiteral("studentId")).toDouble());
            const QString status = record.value(QStringLiteral("status")).toString();
            if (studentId <= 0 || status.isEmpty())
                return badRequest(QStringLiteral("records 元素缺少 studentId 或 status"));
            updates.append({studentId, status});
        }

        QString dbError;
        // 逐条写入备注（状态批量写入，备注单独更新）
        for (const QJsonValue &value : records) {
            const QJsonObject record = value.toObject();
            if (!record.contains(QStringLiteral("note")))
                continue;
            const qint64 studentId =
                static_cast<qint64>(record.value(QStringLiteral("studentId")).toDouble());
            if (!context.repository->setAttendanceNote(
                    id, studentId, record.value(QStringLiteral("note")).toString().trimmed(),
                    &dbError))
                return internalError(dbError);
        }
        if (!context.repository->setAttendanceBatch(id, updates, &dbError))
            return badRequest(dbError);

        recordAudit(context, request, caller, QStringLiteral("attendance.update"),
                    QStringLiteral("更新场次 #%1 考勤 %2 条")
                        .arg(QString::number(id))
                        .arg(updates.size()));

        SessionRow session;
        if (!context.repository->sessionById(id, &session, &dbError))
            return internalError(dbError);
        QJsonObject payload;
        payload.insert(QStringLiteral("session"), api::toJson(session));
        return ov::ok(payload);
    });

    // ---------------- 座位 ----------------
    router.add(QStringLiteral("GET"), QStringLiteral("/api/admin/sessions/:id/seats"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("场次 id 无效"));

        QJsonArray seats;
        QString dbError;
        if (!context.repository->seatsForSession(id, &seats, &dbError))
            return internalError(dbError);

        QJsonObject payload;
        payload.insert(QStringLiteral("seats"), seats);
        payload.insert(QStringLiteral("rows"), 6);
        payload.insert(QStringLiteral("cols"), 4);
        return ov::ok(payload);
    });

    router.add(QStringLiteral("PUT"), QStringLiteral("/api/admin/sessions/:id/seats"),
               [context](const HttpRequest &request) -> HttpResponse {
        const ApiCaller caller = resolveCaller(context, request);
        HttpResponse error;
        if (!requireAdmin(caller, &error))
            return error;
        const qint64 id = parseIdParam(request);
        if (id < 0)
            return badRequest(QStringLiteral("场次 id 无效"));
        QJsonObject body;
        if (!parseJsonObject(request, &body, &error))
            return error;

        const QJsonValue seatsValue = body.value(QStringLiteral("seats"));
        if (!seatsValue.isArray())
            return badRequest(QStringLiteral("seats 必须是数组"));

        QString dbError;
        if (!context.repository->replaceSeats(id, seatsValue.toArray(), &dbError))
            return badRequest(dbError);

        recordAudit(context, request, caller, QStringLiteral("session.seats"),
                    QStringLiteral("更新场次 #%1 座位 %2 个")
                        .arg(QString::number(id))
                        .arg(seatsValue.toArray().size()));
        return jsonOk();
    });
}

} // namespace ov
