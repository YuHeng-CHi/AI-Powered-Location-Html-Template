// ============================================================
// db/schema.cpp
// 职责：建表与迁移：所有列/约束变更都在这里，改动须兼容老库（迁移用 settings 标记位）
// 约定：所有用户输入走 addBindValue；动态表名/列名必须先过白名单再 quoteIdentifier
// ============================================================
#include "database.h"

#include "auth/password.h"

#include <QDebug>
#include <QPair>
#include <QSqlError>
#include <QDateTime>
#include <QSqlQuery>
#include <QStringList>
#include <QVariant>
#include <QVector>

namespace {

/// 幂等加列：老库升级时不写历史迁移脚本，缺哪列补哪列。
bool ensureColumn(QSqlDatabase database, const QString &table, const QString &column,
                  const QString &definition, QString *errorMessage)
{
    QSqlQuery info(database);
    if (!info.exec(QString::fromUtf8("PRAGMA table_info(") + table + QString::fromUtf8(")"))) {
        if (errorMessage)
            *errorMessage = QString::fromUtf8("读取表结构失败：") + info.lastError().text();
        return false;
    }
    while (info.next()) {
        if (info.value(1).toString() == column)
            return true;
    }
    QSqlQuery alter(database);
    if (!alter.exec(QString::fromUtf8("ALTER TABLE ") + table + QString::fromUtf8(" ADD COLUMN ")
                    + column + QString::fromUtf8(" ") + definition)) {
        if (errorMessage)
            *errorMessage = QString::fromUtf8("补列失败（") + table + QString::fromUtf8(".")
                            + column + QString::fromUtf8("）：") + alter.lastError().text();
        return false;
    }
    qInfo().noquote() << QString::fromUtf8("db: 已补列 ") + table + QString::fromUtf8(".") + column;
    return true;
}

} // namespace

namespace ov {

namespace {

/// v2.2 迁移：角色收敛为 admin / student，并新增 student_id 绑定列。
/// SQLite 改不了 CHECK 约束，只能重建表；重建期间关闭外键，避免 auth_tokens 被级联清空。
bool migrateUsersTable(QSqlDatabase database, QString *errorMessage)
{
    QSqlQuery ddl(database);
    if (!ddl.exec(QStringLiteral("SELECT sql FROM sqlite_master WHERE type='table' AND name='users'"))
        || !ddl.next()) {
        return true; // 表还没建，等建表语句创建
    }
    const QString current = ddl.value(0).toString();
    // 关键：把这条语句收尾，否则它持有的 sqlite_master 读锁会让后面的
    // CREATE/DROP TABLE 报 "database table is locked"
    ddl.finish();
    const bool needsRoleMigration = current.contains(QLatin1String("'teacher'"));

    if (!needsRoleMigration) {
        return ensureColumn(database, QStringLiteral("users"), QStringLiteral("student_id"),
                            QStringLiteral("INTEGER REFERENCES students(id) ON DELETE SET NULL"),
                            errorMessage);
    }

    qInfo().noquote() << "db: 迁移 users 表（角色收敛为 admin/student，新增 student_id）";
    {
        QSqlQuery pragma(database);
        pragma.exec(QStringLiteral("PRAGMA foreign_keys = OFF"));
        pragma.finish();
    }
    if (!database.transaction()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法开启 users 迁移事务");
        return false;
    }

    const QStringList statements = {
        QStringLiteral(R"sql(
CREATE TABLE users_v22 (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    username      TEXT    NOT NULL UNIQUE,
    password_hash TEXT    NOT NULL,
    salt          TEXT    NOT NULL,
    iterations    INTEGER NOT NULL DEFAULT 120000,
    display_name  TEXT    NOT NULL DEFAULT '',
    role          TEXT    NOT NULL DEFAULT 'student' CHECK (role IN ('admin', 'student')),
    student_id    INTEGER REFERENCES students(id) ON DELETE SET NULL,
    created_at    TEXT    NOT NULL,
    last_login_at TEXT
))sql"),
        QStringLiteral("INSERT INTO users_v22 (id, username, password_hash, salt, iterations, "
                       "display_name, role, student_id, created_at, last_login_at) "
                       "SELECT id, username, password_hash, salt, iterations, display_name, "
                       "CASE WHEN role = 'teacher' THEN 'student' ELSE role END, "
                       "NULL, created_at, last_login_at FROM users"),
        QStringLiteral("DROP TABLE users"),
        QStringLiteral("ALTER TABLE users_v22 RENAME TO users"),
    };

    for (const QString &sql : statements) {
        QSqlQuery query(database);
        if (!query.exec(sql)) {
            database.rollback();
            QSqlQuery restore(database);
            restore.exec(QStringLiteral("PRAGMA foreign_keys = ON"));
            if (errorMessage)
                *errorMessage = QStringLiteral("users 表迁移失败：") + query.lastError().text();
            return false;
        }
    }
    if (!database.commit()) {
        database.rollback();
        if (errorMessage)
            *errorMessage = QStringLiteral("users 表迁移提交失败");
        return false;
    }
    {
        QSqlQuery restore(database);
        restore.exec(QStringLiteral("PRAGMA foreign_keys = ON"));
        restore.finish();
    }

    // 一个学生最多绑定一个账号
    QSqlQuery index(database);
    index.exec(QStringLiteral("CREATE UNIQUE INDEX IF NOT EXISTS idx_users_student "
                              "ON users(student_id) WHERE student_id IS NOT NULL"));
    qInfo().noquote() << "db: users 表迁移完成";
    return true;
}

} // namespace
bool Database::createSchema(QString *errorMessage)
{
    QSqlDatabase database = connection();
    const QStringList statements = {
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS users (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    username      TEXT    NOT NULL UNIQUE,
    password_hash TEXT    NOT NULL,
    salt          TEXT    NOT NULL,
    iterations    INTEGER NOT NULL DEFAULT 120000,
    display_name  TEXT    NOT NULL DEFAULT '',
    role          TEXT    NOT NULL DEFAULT 'student'
                          CHECK (role IN ('admin', 'student')),
    student_id    INTEGER REFERENCES students(id) ON DELETE SET NULL,
    created_at    TEXT    NOT NULL,
    last_login_at TEXT
))sql"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS auth_tokens (
    token      TEXT    PRIMARY KEY,
    user_id    INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    created_at TEXT    NOT NULL,
    expires_at TEXT    NOT NULL,
    user_agent TEXT    NOT NULL DEFAULT '',
    ip         TEXT    NOT NULL DEFAULT ''
))sql"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_auth_tokens_user ON auth_tokens(user_id)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_auth_tokens_expires ON auth_tokens(expires_at)"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS students (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    student_no TEXT    NOT NULL UNIQUE,
    name       TEXT    NOT NULL
))sql"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS checkin_sessions (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    date        TEXT    NOT NULL,
    course      TEXT    NOT NULL,
    total       INTEGER NOT NULL,
    present     INTEGER NOT NULL,
    late        INTEGER NOT NULL,
    early       INTEGER NOT NULL,
    absent      INTEGER NOT NULL,
    leave_count INTEGER NOT NULL DEFAULT 0,
    rate        REAL    NOT NULL,
    avg_time    TEXT    NOT NULL DEFAULT '',
    weekday     INTEGER NOT NULL DEFAULT 0,
    realtime    INTEGER NOT NULL DEFAULT 0,
    window_start TEXT    NOT NULL DEFAULT '',
    window_end   TEXT    NOT NULL DEFAULT '',
    classroom_id INTEGER NOT NULL DEFAULT 0,
    special_count INTEGER NOT NULL DEFAULT 0
))sql"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS attendance_records (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    session_id INTEGER NOT NULL REFERENCES checkin_sessions(id) ON DELETE CASCADE,
    student_id INTEGER NOT NULL REFERENCES students(id) ON DELETE CASCADE,
    status     TEXT    NOT NULL,
    note       TEXT    NOT NULL DEFAULT '',
    UNIQUE (session_id, student_id)
))sql"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_attendance_session ON attendance_records(session_id)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_attendance_student ON attendance_records(student_id)"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS session_seats (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    session_id INTEGER NOT NULL REFERENCES checkin_sessions(id) ON DELETE CASCADE,
    student_id INTEGER NOT NULL REFERENCES students(id) ON DELETE CASCADE,
    col        INTEGER NOT NULL CHECK (col BETWEEN 0 AND 3),
    row        INTEGER NOT NULL CHECK (row BETWEEN 1 AND 6),
    note       TEXT,
    UNIQUE (session_id, student_id)
))sql"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_session_seats_session ON session_seats(session_id)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_sessions_date ON checkin_sessions(date)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_students_no ON students(student_no)"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS settings (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL DEFAULT ''
))sql"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS audit_log (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    user_id    INTEGER,
    username   TEXT NOT NULL DEFAULT '',
    action     TEXT NOT NULL,
    detail     TEXT NOT NULL DEFAULT '',
    ip         TEXT NOT NULL DEFAULT '',
    created_at TEXT NOT NULL
))sql"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_audit_created ON audit_log(created_at)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_audit_action ON audit_log(action)"),

        // ---- 以下四张表服务于未来接入：WPS 文档 / 微信群 Bot / 地理位置签到 ----
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS classrooms (
    id               INTEGER PRIMARY KEY AUTOINCREMENT,
    name             TEXT    NOT NULL UNIQUE,
    latitude         REAL    NOT NULL,
    longitude        REAL    NOT NULL,
    radius_m         INTEGER NOT NULL DEFAULT 120,
    accuracy_limit_m INTEGER NOT NULL DEFAULT 50,
    note             TEXT    NOT NULL DEFAULT ''
))sql"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS api_clients (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    name         TEXT    NOT NULL,
    scopes       TEXT    NOT NULL DEFAULT '',
    bound_ip     TEXT    NOT NULL DEFAULT '',
    key_hash     TEXT    NOT NULL UNIQUE,
    revoked      INTEGER NOT NULL DEFAULT 0,
    created_at   TEXT    NOT NULL,
    last_used_at TEXT    NOT NULL DEFAULT ''
))sql"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS identities (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    channel     TEXT    NOT NULL,
    external_id TEXT    NOT NULL,
    student_id  INTEGER NOT NULL REFERENCES students(id) ON DELETE CASCADE,
    created_at  TEXT    NOT NULL,
    UNIQUE (channel, external_id)
))sql"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_identities_student ON identities(student_id)"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS checkin_events (
    id              INTEGER PRIMARY KEY AUTOINCREMENT,
    channel         TEXT    NOT NULL,
    session_id      INTEGER NOT NULL,
    student_id      INTEGER NOT NULL,
    status          TEXT    NOT NULL,
    occurred_at     TEXT    NOT NULL,
    received_at     TEXT    NOT NULL,
    confidence      REAL    NOT NULL DEFAULT 1.0,
    idempotency_key TEXT    NOT NULL DEFAULT '',
    result          TEXT    NOT NULL DEFAULT 'accepted',
    reason          TEXT    NOT NULL DEFAULT '',
    evidence        TEXT    NOT NULL DEFAULT '{}'
))sql"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_events_session ON checkin_events(session_id)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_events_student ON checkin_events(student_id)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_events_occurred ON checkin_events(occurred_at)"),
        // 幂等键唯一，但允许空串（人工补签不需要幂等键）
        QStringLiteral("CREATE UNIQUE INDEX IF NOT EXISTS idx_events_idem ON checkin_events("
                       "idempotency_key) WHERE idempotency_key <> ''"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS integration_outbox (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    topic      TEXT    NOT NULL,
    payload    TEXT    NOT NULL DEFAULT '{}',
    status     TEXT    NOT NULL DEFAULT 'pending',
    attempts   INTEGER NOT NULL DEFAULT 0,
    last_error TEXT    NOT NULL DEFAULT '',
    created_at TEXT    NOT NULL,
    updated_at TEXT    NOT NULL DEFAULT ''
))sql"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_outbox_status ON integration_outbox(status)"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS wps_staging (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    person      TEXT    NOT NULL,
    student_no  TEXT    NOT NULL DEFAULT '',
    student_id  INTEGER NOT NULL DEFAULT 0,
    status      TEXT    NOT NULL DEFAULT 'present',
    note        TEXT    NOT NULL DEFAULT '',
    outcome     TEXT    NOT NULL DEFAULT 'staged',
    message     TEXT    NOT NULL DEFAULT '',
    raw_json    TEXT    NOT NULL DEFAULT '',
    pushed_at   TEXT    NOT NULL,
    session_id  INTEGER NOT NULL DEFAULT 0,
    archived_at TEXT    NOT NULL DEFAULT '',
    aid         TEXT    NOT NULL DEFAULT '',
    edit_count  INTEGER NOT NULL DEFAULT 0
))sql"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_staging_pushed ON wps_staging(pushed_at)"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS wps_forms (
    id                INTEGER PRIMARY KEY AUTOINCREMENT,
    name              TEXT    NOT NULL DEFAULT '',
    form_id           TEXT    NOT NULL DEFAULT '',
    token             TEXT    NOT NULL DEFAULT '',
    target_session_id INTEGER NOT NULL DEFAULT 0,
    last_push_at      TEXT    NOT NULL DEFAULT '',
    last_bind_at      TEXT    NOT NULL DEFAULT '',
    created_at        TEXT    NOT NULL
))sql"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_staging_session ON wps_staging(session_id)"),
    };

    for (const QString &sql : statements) {
        QSqlQuery query(database);
        if (!query.exec(sql)) {
            if (errorMessage) {
                *errorMessage = QStringLiteral("建表失败：") + query.lastError().text();
            }
            return false;
        }
    }

    if (!ensureColumn(database, QStringLiteral("wps_staging"), QStringLiteral("form_id"),
                      QStringLiteral("INTEGER NOT NULL DEFAULT 0"), errorMessage))
        return false;

    // 老版本用「全局令牌 + 单一表单名」，升级后迁移成 wps_forms 的第一行
    {
        QSqlQuery countQuery(database);
        if (countQuery.exec(QStringLiteral("SELECT COUNT(*) FROM wps_forms")) && countQuery.next()
            && countQuery.value(0).toInt() == 0) {
            QSqlQuery oldQuery(database);
            QString oldToken, oldName, oldTarget;
            if (oldQuery.exec(QStringLiteral("SELECT key, value FROM settings WHERE key IN "
                                             "('wps.webhookToken','wps.formName','wps.sessionId')"))) {
                while (oldQuery.next()) {
                    const QString key = oldQuery.value(0).toString();
                    const QString value = oldQuery.value(1).toString();
                    if (key == QLatin1String("wps.webhookToken")) oldToken = value;
                    else if (key == QLatin1String("wps.formName")) oldName = value;
                    else if (key == QLatin1String("wps.sessionId")) oldTarget = value;
                }
            }
            if (!oldToken.isEmpty()) {
                QSqlQuery insert(database);
                insert.prepare(QStringLiteral(
                    "INSERT INTO wps_forms (name, token, target_session_id, created_at) "
                    "VALUES (?, ?, ?, ?)"));
                insert.addBindValue(oldName.isEmpty() ? QStringLiteral("WPS 签到表单") : oldName);
                insert.addBindValue(oldToken);
                insert.addBindValue(oldTarget.toLongLong());
                insert.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
                if (!insert.exec())
                    return false;
            }
        }
    }

    // 特殊情况状态引入后，旧的 CHECK 约束会让统计更新失败：重建一次表
    {
        QSqlQuery flagQuery(database);
        bool migrated = false;
        if (flagQuery.exec(QStringLiteral(
                "SELECT value FROM settings WHERE key = 'migrate.special_count'"))
            && flagQuery.next())
            migrated = true;
        if (!migrated) {
            const QStringList ddl = {
                QStringLiteral("CREATE TABLE IF NOT EXISTS checkin_sessions_new ("
                               "id INTEGER PRIMARY KEY AUTOINCREMENT, date TEXT NOT NULL UNIQUE, "
                               "course TEXT NOT NULL, total INTEGER NOT NULL, present INTEGER NOT NULL, "
                               "late INTEGER NOT NULL, early INTEGER NOT NULL, absent INTEGER NOT NULL, "
                               "leave_count INTEGER NOT NULL DEFAULT 0, rate REAL NOT NULL, "
                               "avg_time TEXT NOT NULL DEFAULT '', weekday INTEGER NOT NULL DEFAULT 0, "
                               "realtime INTEGER NOT NULL DEFAULT 0, window_start TEXT NOT NULL DEFAULT '', "
                               "window_end TEXT NOT NULL DEFAULT '', classroom_id INTEGER NOT NULL DEFAULT 0, "
                               "special_count INTEGER NOT NULL DEFAULT 0)"),
                QStringLiteral("INSERT OR IGNORE INTO checkin_sessions_new "
                               "(id, date, course, total, present, late, early, absent, leave_count, "
                               " rate, avg_time, weekday, realtime, window_start, window_end, classroom_id) "
                               "SELECT id, date, course, total, present, late, early, absent, leave_count, "
                               " rate, avg_time, weekday, realtime, window_start, window_end, classroom_id "
                               "FROM checkin_sessions"),
                QStringLiteral("DROP TABLE checkin_sessions"),
                QStringLiteral("ALTER TABLE checkin_sessions_new RENAME TO checkin_sessions"),
                QStringLiteral("INSERT OR REPLACE INTO settings(key, value) "
                               "VALUES('migrate.special_count', '1')"),
            };
            for (const QString &sql : ddl) {
                QSqlQuery q(database);
                if (!q.exec(sql)) {
                    if (errorMessage)
                        *errorMessage = QStringLiteral("升级场次表失败：") + q.lastError().text();
                    return false;
                }
            }
        }
    }

    // 「特殊情况」状态让旧的 status CHECK 失效：重建一次明细表
    {
        QSqlQuery flagQuery(database);
        bool migrated = false;
        if (flagQuery.exec(QStringLiteral(
                "SELECT value FROM settings WHERE key = 'migrate.special_status'"))
            && flagQuery.next())
            migrated = true;
        if (!migrated) {
            const QStringList ddl = {
                QStringLiteral("CREATE TABLE IF NOT EXISTS attendance_records_new ("
                               "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                               "session_id INTEGER NOT NULL REFERENCES checkin_sessions(id) ON DELETE CASCADE, "
                               "student_id INTEGER NOT NULL REFERENCES students(id) ON DELETE CASCADE, "
                               "status TEXT NOT NULL, UNIQUE (session_id, student_id))"),
                QStringLiteral("INSERT OR IGNORE INTO attendance_records_new "
                               "(id, session_id, student_id, status) "
                               "SELECT id, session_id, student_id, status FROM attendance_records"),
                QStringLiteral("DROP TABLE attendance_records"),
                QStringLiteral("ALTER TABLE attendance_records_new RENAME TO attendance_records"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS idx_attendance_session ON attendance_records(session_id)"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS idx_attendance_student ON attendance_records(student_id)"),
                QStringLiteral("INSERT OR REPLACE INTO settings(key, value) "
                               "VALUES('migrate.special_status', '1')"),
            };
            for (const QString &sql : ddl) {
                QSqlQuery q(database);
                if (!q.exec(sql)) {
                    if (errorMessage)
                        *errorMessage = QStringLiteral("升级考勤明细表失败：") + q.lastError().text();
                    return false;
                }
            }
        }
    }

    // 同一天可以有多节课；考勤明细增加备注。旧库需要重建这两张表。
    {
        QSqlQuery flagQuery(database);
        bool migrated = false;
        if (flagQuery.exec(QStringLiteral(
                "SELECT value FROM settings WHERE key = 'migrate.multi_session_note'"))
            && flagQuery.next())
            migrated = true;
        if (!migrated) {
            QSqlQuery pragma(database);
            pragma.exec(QStringLiteral("PRAGMA foreign_keys = OFF"));
            const QStringList ddl = {
                QStringLiteral("CREATE TABLE IF NOT EXISTS checkin_sessions_new ("
                               "id INTEGER PRIMARY KEY AUTOINCREMENT, date TEXT NOT NULL, "
                               "course TEXT NOT NULL, total INTEGER NOT NULL, present INTEGER NOT NULL, "
                               "late INTEGER NOT NULL, early INTEGER NOT NULL, absent INTEGER NOT NULL, "
                               "leave_count INTEGER NOT NULL DEFAULT 0, rate REAL NOT NULL, "
                               "avg_time TEXT NOT NULL DEFAULT '', weekday INTEGER NOT NULL DEFAULT 0, "
                               "realtime INTEGER NOT NULL DEFAULT 0, window_start TEXT NOT NULL DEFAULT '', "
                               "window_end TEXT NOT NULL DEFAULT '', classroom_id INTEGER NOT NULL DEFAULT 0, "
                               "special_count INTEGER NOT NULL DEFAULT 0)"),
                QStringLiteral("INSERT OR IGNORE INTO checkin_sessions_new "
                               "(id, date, course, total, present, late, early, absent, leave_count, "
                               " rate, avg_time, weekday, realtime, window_start, window_end, "
                               " classroom_id, special_count) "
                               "SELECT id, date, course, total, present, late, early, absent, leave_count, "
                               " rate, avg_time, weekday, realtime, window_start, window_end, "
                               " classroom_id, special_count FROM checkin_sessions"),
                QStringLiteral("CREATE TABLE IF NOT EXISTS attendance_records_new ("
                               "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                               "session_id INTEGER NOT NULL, student_id INTEGER NOT NULL, "
                               "status TEXT NOT NULL, note TEXT NOT NULL DEFAULT '', "
                               "UNIQUE (session_id, student_id))"),
                QStringLiteral("INSERT OR IGNORE INTO attendance_records_new "
                               "(id, session_id, student_id, status) "
                               "SELECT id, session_id, student_id, status FROM attendance_records"),
                QStringLiteral("DROP TABLE IF EXISTS attendance_records"),
                QStringLiteral("DROP TABLE IF EXISTS checkin_sessions"),
                QStringLiteral("ALTER TABLE checkin_sessions_new RENAME TO checkin_sessions"),
                QStringLiteral("ALTER TABLE attendance_records_new RENAME TO attendance_records"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS idx_sessions_date ON checkin_sessions(date)"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS idx_attendance_session ON attendance_records(session_id)"),
                QStringLiteral("CREATE INDEX IF NOT EXISTS idx_attendance_student ON attendance_records(student_id)"),
                QStringLiteral("INSERT OR REPLACE INTO settings(key, value) "
                               "VALUES('migrate.multi_session_note', '1')"),
            };
            for (const QString &sql : ddl) {
                QSqlQuery q(database);
                if (!q.exec(sql)) {
                    if (errorMessage)
                        *errorMessage = QStringLiteral("升级场次/考勤表失败：") + q.lastError().text();
                    return false;
                }
            }
            QSqlQuery restore(database);
            restore.exec(QStringLiteral("PRAGMA foreign_keys = ON"));
        }
    }

    // 出勤率口径变更（分母剔除请假/特殊情况）：历史场次按新公式回填一次
    {
        QSqlQuery flagQuery(database);
        bool migrated = false;
        if (flagQuery.exec(QStringLiteral(
                "SELECT value FROM settings WHERE key = 'migrate.rate_v2'"))
            && flagQuery.next())
            migrated = true;
        if (!migrated) {
            QSqlQuery update(database);
            if (!update.exec(QStringLiteral(
                    "UPDATE checkin_sessions SET rate = CASE "
                    "WHEN (total - leave_count - special_count) > 0 "
                    "THEN ROUND(present * 100.0 / (total - leave_count - special_count), 1) "
                    "ELSE 0 END"))) {
                if (errorMessage)
                    *errorMessage = QStringLiteral("回填出勤率失败：") + update.lastError().text();
                return false;
            }
            QSqlQuery mark(database);
            mark.exec(QStringLiteral(
                "INSERT OR REPLACE INTO settings(key, value) VALUES('migrate.rate_v2', '1')"));
        }
    }

    // 历史暂存记录没有 form_id：如果系统里只有一张表单，就统一归给它
    {
        QSqlQuery flagQuery(database);
        bool migrated = false;
        if (flagQuery.exec(QStringLiteral(
                "SELECT value FROM settings WHERE key = 'migrate.staging_form_id'"))
            && flagQuery.next())
            migrated = true;
        if (!migrated) {
            int formCount = 0;
            QSqlQuery countQuery(database);
            if (countQuery.exec(QStringLiteral("SELECT COUNT(*) FROM wps_forms")) && countQuery.next())
                formCount = countQuery.value(0).toInt();
            if (formCount == 1) {
                QSqlQuery update(database);
                update.exec(QStringLiteral(
                    "UPDATE wps_staging SET form_id = (SELECT id FROM wps_forms LIMIT 1) "
                    "WHERE COALESCE(form_id, 0) = 0"));
            }
            QSqlQuery mark(database);
            mark.exec(QStringLiteral(
                "INSERT OR REPLACE INTO settings(key, value) "
                "VALUES('migrate.staging_form_id', '1')"));
        }
    }

    if (!migrateUsersTable(database, errorMessage))
        return false;

    // ---- 增量补列：老库升级走这里，不写历史迁移脚本 ----
    // 签到时间窗与教室在 v2.1 引入，旧库需要用 ALTER 补齐。
    // WPS 表单提交后可能被修改：用 aid 定位同一条答卷并原地更新
    if (!ensureColumn(database, QStringLiteral("wps_staging"), QStringLiteral("aid"),
                      QStringLiteral("TEXT NOT NULL DEFAULT ''"), errorMessage))
        return false;
    if (!ensureColumn(database, QStringLiteral("wps_staging"), QStringLiteral("edit_count"),
                      QStringLiteral("INTEGER NOT NULL DEFAULT 0"), errorMessage))
        return false;

    const QVector<QPair<QString, QString>> sessionColumns = {
        {QStringLiteral("window_start"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("window_end"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("classroom_id"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")},
    };
    for (const auto &column : sessionColumns) {
        if (!ensureColumn(database, QStringLiteral("checkin_sessions"), column.first,
                          column.second, errorMessage)) {
            return false;
        }
    }
    return true;
}


} // namespace ov
