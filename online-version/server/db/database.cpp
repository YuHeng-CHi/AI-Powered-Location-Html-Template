#include "database.h"

#include "auth/password.h"

#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>
#include <QVariant>
#include <algorithm>
#include <cmath>

namespace {

// ============================================================
// 种子数据来源：web/src/js/data.js（真实名单 / 座位 / 请假名单）
// ============================================================

const QStringList &rosterNames()
{
    static const QStringList names = {
        QStringLiteral("吴逸江"), QStringLiteral("杨铠瑜"), QStringLiteral("孙政语"),
        QStringLiteral("费庄裕"), QStringLiteral("傅阳"), QStringLiteral("廖怡然"),
        QStringLiteral("陈康熙"), QStringLiteral("唐于皓"), QStringLiteral("吕鸿睿"),
        QStringLiteral("孙琳雅"), QStringLiteral("何梓祺"), QStringLiteral("张梓莹"),
        QStringLiteral("齐桓"), QStringLiteral("谷佳悦"), QStringLiteral("卢承琦"),
        QStringLiteral("路阳"), QStringLiteral("江昱"), QStringLiteral("孟子祺"),
        QStringLiteral("段宇涵"), QStringLiteral("迟钰恒"), QStringLiteral("孙畅"),
        QStringLiteral("张家侨"), QStringLiteral("王宇轩"), QStringLiteral("刘晗培"),
        QStringLiteral("郭滨榕"), QStringLiteral("方一哲"), QStringLiteral("张璨"),
        QStringLiteral("李冠葶"),
    };
    return names;
}

const QStringList &courseNames()
{
    static const QStringList courses = {
        QStringLiteral("线性代数"), QStringLiteral("数据结构"), QStringLiteral("操作系统"),
        QStringLiteral("英语精读"), QStringLiteral("体育"),
    };
    return courses;
}

const QStringList &latestLeaveNames()
{
    static const QStringList names = {
        QStringLiteral("齐桓"), QStringLiteral("张璨"), QStringLiteral("李冠葶"),
    };
    return names;
}

struct SeatSeed
{
    const char *name;
    int col;   ///< 0=左侧 1=中左 2=中右 3=右侧
    int row;   ///< 1=最前排 … 6=最后排
    const char *note; ///< nullptr 表示无备注
};

const QVector<SeatSeed> &latestSeats()
{
    static const QVector<SeatSeed> seats = {
        {"孙政语", 3, 1, nullptr},
        {"傅阳", 3, 1, nullptr},
        {"廖怡然", 1, 1, nullptr},
        {"吴逸江", 3, 2, nullptr},
        {"吕鸿睿", 1, 3, nullptr},
        {"路阳", 1, 3, nullptr},
        {"费庄裕", 0, 4, nullptr},
        {"王宇轩", 0, 4, nullptr},
        {"卢承琦", 1, 4, nullptr},
        {"何梓祺", 2, 4, nullptr},
        {"谷佳悦", 2, 4, nullptr},
        {"杨铠瑜", 3, 4, nullptr},
        {"孙琳雅", 3, 4, nullptr},
        {"段宇涵", 0, 5, nullptr},
        {"迟钰恒", 0, 5, nullptr},
        {"刘晗培", 0, 5, nullptr},
        {"陈康熙", 1, 5, nullptr},
        {"方一哲", 1, 5, nullptr},
        {"江昱", 2, 5, "约位"},
        {"张家侨", 0, 6, nullptr},
        {"张梓莹", 1, 6, nullptr},
        {"孟子祺", 2, 6, nullptr},
        {"唐于皓", 3, 6, nullptr},
        {"孙畅", 3, 6, nullptr},
        {"郭滨榕", 3, 6, "靠门"},
    };
    return seats;
}

constexpr int kRosterSize = 28;
constexpr int kHistoricalSessions = 29;
constexpr int kTotalSessions = 30;
constexpr int kTotalSeats = 25;

// ============================================================
// 确定性随机工具（不依赖系统随机源，重复建库结果完全一致）
// ============================================================

/// mulberry32：与 web/src/js/data.js 中演示数据生成器同族的确定性 PRNG。
class Rng
{
public:
    explicit Rng(quint32 seed) : m_state(seed) {}

    quint32 nextU32()
    {
        m_state += 0x6D2B79F5u;
        quint32 value = m_state;
        value = (value ^ (value >> 15)) * (1u | value);
        value = (value + ((value ^ (value >> 7)) * (61u | value))) ^ value;
        return value ^ (value >> 14);
    }

    double nextDouble() { return (nextU32() >> 8) / 16777216.0; }

private:
    quint32 m_state;
};

/// splitmix32：把固定下标散列成 [0,1) 的确定性权重。
quint32 splitmix32(quint32 value)
{
    value += 0x9E3779B9u;
    value = (value ^ (value >> 16)) * 0x21F0AAADu;
    value = (value ^ (value >> 15)) * 0x735A2D97u;
    return value ^ (value >> 15);
}

double unitFrom(quint32 seed)
{
    return (splitmix32(seed) >> 8) / 16777216.0;
}

double roundOne(double value)
{
    return std::round(value * 10.0) / 10.0;
}

// ============================================================
// 场次种子（29 场历史 + 1 场真实接龙）
// ============================================================

struct SessionSeed
{
    QString isoDate;
    QString course;
    int total = 0;
    int present = 0;
    int late = 0;
    int early = 0;
    int absent = 0;
    int leave = 0;
    double rate = 0.0;
    QString avgTime;
    int weekday = 0;
    bool realtime = false;
};

QVector<SessionSeed> buildSessionSeeds()
{
    QVector<SessionSeed> seeds;
    seeds.reserve(kTotalSessions);

    Rng rng(20261127u);
    const QDate startDate(2026, 10, 19);
    const QDate latestDate(2026, 11, 27);
    double drift = 0.84 + rng.nextDouble() * 0.06;
    QDate date = startDate;

    // 29 场历史：2026-10-19 起每个工作日一场（跳过最新场 11/27），出勤率在 78%–100% 波动。
    while (seeds.size() < kHistoricalSessions) {
        const int dayOfWeek = date.dayOfWeek();
        const bool isWorkday = dayOfWeek >= 1 && dayOfWeek <= 5;
        if (isWorkday && date != latestDate) {
            drift += (rng.nextDouble() - 0.5) * 0.06;
            drift = std::clamp(drift, 0.78, 1.0);

            SessionSeed seed;
            seed.isoDate = date.toString(Qt::ISODate);
            seed.course = courseNames().at(
                int(rng.nextDouble() * courseNames().size()) % courseNames().size());
            seed.total = kRosterSize;
            seed.present = std::clamp(qRound(seed.total * drift), 0, seed.total);
            const int missing = seed.total - seed.present;
            seed.absent = std::clamp(qRound(missing * (0.45 + rng.nextDouble() * 0.30)),
                                     0, missing);
            const int afterAbsent = missing - seed.absent;
            seed.late = std::clamp(qRound(afterAbsent * (0.55 + rng.nextDouble() * 0.30)),
                                   0, afterAbsent);
            seed.early = afterAbsent - seed.late;
            seed.leave = 0;
            seed.rate = roundOne(seed.present * 100.0 / seed.total);
            const int minute = 45 + int(rng.nextDouble() * 12.0);
            seed.avgTime = QStringLiteral("07:") + QStringLiteral("%1").arg(minute, 2, 10, QLatin1Char('0'));
            seed.weekday = dayOfWeek - 1;
            seed.realtime = false;
            seeds.append(seed);
        }
        date = date.addDays(1);
    }

    // 最新一场：2026-11-27 线性代数早八真实接龙（total 28、present 25、leave 3）。
    SessionSeed latest;
    latest.isoDate = latestDate.toString(Qt::ISODate);
    latest.course = QStringLiteral("线性代数");
    latest.total = kRosterSize;
    latest.present = 25;
    latest.late = 0;
    latest.early = 0;
    latest.absent = 0;
    latest.leave = 3;
    latest.rate = roundOne(latest.present * 100.0 / latest.total);
    latest.avgTime = QStringLiteral("07:52");
    latest.weekday = latestDate.dayOfWeek() - 1;
    latest.realtime = true;
    seeds.append(latest);
    return seeds;
}

// ============================================================
// 出勤记录分配（确定性，且与场次统计完全一致）
// ============================================================

struct StudentProfile
{
    double miss = 1.0;
    double late = 1.0;
    double early = 1.0;
};

QVector<StudentProfile> buildStudentProfiles()
{
    QVector<StudentProfile> profiles(kRosterSize);
    for (int i = 0; i < profiles.size(); ++i) {
        profiles[i].miss = 0.80 + unitFrom(0x1000u + quint32(i) * 131u) * 0.60;
        profiles[i].late = 0.80 + unitFrom(0x2000u + quint32(i) * 131u) * 0.60;
        profiles[i].early = 0.80 + unitFrom(0x3000u + quint32(i) * 131u) * 0.60;
    }
    // 重点观察对象：出勤率明显偏低（供主页预警卡演示）
    profiles[6].miss = 7.0;   // 陈康熙
    profiles[18].miss = 7.0;  // 段宇涵
    // 迟到常客
    profiles[12].late = 9.0;  // 齐桓
    profiles[23].late = 9.0;  // 刘晗培
    return profiles;
}

/// 依据场次统计（present/late/early/absent/leave）确定性地给 28 名学生分配状态。
QVector<QString> assignStatuses(const SessionSeed &seed, int sessionIndex,
                                const QVector<StudentProfile> &profiles)
{
    const int count = profiles.size();
    QVector<QString> statuses(count, QStringLiteral("present"));
    QVector<bool> assigned(count, false);
    Rng rng(0x5EED0000u + quint32(sessionIndex) * 2654435761u + 17u);

    const auto pick = [&](int wanted, const std::function<double(int)> &weightFor,
                          const QString &status) {
        if (wanted <= 0)
            return;
        QVector<QPair<double, int>> scores;
        scores.reserve(count);
        for (int i = 0; i < count; ++i) {
            if (assigned[i])
                continue;
            const double noise = 0.35 + rng.nextDouble();
            scores.append({weightFor(i) * noise, i});
        }
        std::sort(scores.begin(), scores.end(),
                  [](const QPair<double, int> &left, const QPair<double, int> &right) {
                      if (left.first != right.first)
                          return left.first > right.first;
                      return left.second < right.second;
                  });
        for (int k = 0; k < wanted && k < scores.size(); ++k) {
            statuses[scores[k].second] = status;
            assigned[scores[k].second] = true;
        }
    };

    pick(seed.absent, [&profiles](int i) { return profiles[i].miss; }, QStringLiteral("absent"));
    pick(seed.late, [&profiles](int i) { return profiles[i].late; }, QStringLiteral("late"));
    pick(seed.early, [&profiles](int i) { return profiles[i].early; }, QStringLiteral("early"));
    return statuses;
}

/// 最新一场：请假名单固定为 齐桓 / 张璨 / 李冠葶，其余 25 人到场。
QVector<QString> buildLatestStatuses()
{
    const QStringList &names = rosterNames();
    QVector<QString> statuses(names.size(), QStringLiteral("present"));
    for (const QString &leaveName : latestLeaveNames()) {
        const int index = names.indexOf(leaveName);
        if (index >= 0)
            statuses[index] = QStringLiteral("leave");
    }
    return statuses;
}

/// 校验一组状态数量与场次统计一致。
bool statusesMatch(const QVector<QString> &statuses, const SessionSeed &seed)
{
    int present = 0;
    int late = 0;
    int early = 0;
    int absent = 0;
    int leave = 0;
    for (const QString &status : statuses) {
        if (status == QLatin1String("present"))
            ++present;
        else if (status == QLatin1String("late"))
            ++late;
        else if (status == QLatin1String("early"))
            ++early;
        else if (status == QLatin1String("absent"))
            ++absent;
        else if (status == QLatin1String("leave"))
            ++leave;
    }
    return present == seed.present && late == seed.late && early == seed.early
        && absent == seed.absent && leave == seed.leave;
}

} // namespace

namespace ov {

Database::Database() = default;

Database::~Database()
{
    close();
}

bool Database::open(const QString &filePath, QString *errorMessage)
{
    close();
    if (filePath.trimmed().isEmpty()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("数据库路径为空");
        return false;
    }

    const QString absolutePath = QFileInfo(filePath).absoluteFilePath();
    const QString directory = QFileInfo(absolutePath).absolutePath();
    if (!QDir().mkpath(directory)) {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法创建数据库目录：") + directory;
        return false;
    }

    m_connectionName = QStringLiteral("ov_sqlite_%1")
                           .arg(reinterpret_cast<quintptr>(this), 0, 16);
    bool opened = false;
    {
        QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                          m_connectionName);
        database.setDatabaseName(absolutePath);
        opened = database.open();
        if (!opened && errorMessage)
            *errorMessage = QStringLiteral("无法打开数据库：") + database.lastError().text();
    }

    if (!opened) {
        close();
        return false;
    }

    m_filePath = absolutePath;

    if (!configureConnection(errorMessage) || !createSchema(errorMessage)
        || !seedInitialData(errorMessage)) {
        close();
        return false;
    }
    return true;
}

void Database::close()
{
    if (!m_connectionName.isEmpty()) {
        {
            QSqlDatabase database = QSqlDatabase::database(m_connectionName, false);
            if (database.isValid() && database.isOpen())
                database.close();
        }
        QSqlDatabase::removeDatabase(m_connectionName);
        m_connectionName.clear();
    }
    m_filePath.clear();
}

bool Database::isOpen() const
{
    if (m_connectionName.isEmpty())
        return false;
    const QSqlDatabase database = QSqlDatabase::database(m_connectionName, false);
    return database.isValid() && database.isOpen();
}

QSqlDatabase Database::connection() const
{
    if (m_connectionName.isEmpty())
        return QSqlDatabase();
    return QSqlDatabase::database(m_connectionName, false);
}

bool Database::configureConnection(QString *errorMessage)
{
    QSqlDatabase database = connection();
    if (!database.isValid() || !database.isOpen()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("数据库连接无效");
        return false;
    }

    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("PRAGMA foreign_keys = ON"))) {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法启用外键约束：") + query.lastError().text();
        return false;
    }
    if (!query.exec(QStringLiteral("PRAGMA journal_mode = WAL")))
        qWarning() << "db: PRAGMA journal_mode=WAL failed:" << query.lastError().text();
    if (!query.exec(QStringLiteral("PRAGMA busy_timeout = 5000")))
        qWarning() << "db: PRAGMA busy_timeout failed:" << query.lastError().text();
    if (!query.exec(QStringLiteral("PRAGMA synchronous = NORMAL")))
        qWarning() << "db: PRAGMA synchronous failed:" << query.lastError().text();
    return true;
}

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
    role          TEXT    NOT NULL DEFAULT 'teacher'
                          CHECK (role IN ('admin', 'teacher', 'student')),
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
    date        TEXT    NOT NULL UNIQUE,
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
    CHECK (present + late + early + absent + leave_count = total)
))sql"),
        QStringLiteral(R"sql(
CREATE TABLE IF NOT EXISTS attendance_records (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    session_id INTEGER NOT NULL REFERENCES checkin_sessions(id) ON DELETE CASCADE,
    student_id INTEGER NOT NULL REFERENCES students(id) ON DELETE CASCADE,
    status     TEXT    NOT NULL CHECK (status IN ('present', 'late', 'early', 'absent', 'leave')),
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
    return true;
}

bool Database::seedInitialData(QString *errorMessage)
{
    QSqlDatabase database = connection();

    {
        QSqlQuery countQuery(database);
        if (!countQuery.exec(QStringLiteral("SELECT COUNT(*) FROM users"))) {
            if (errorMessage)
                *errorMessage = QStringLiteral("检查 users 表失败：") + countQuery.lastError().text();
            return false;
        }
        if (countQuery.next() && countQuery.value(0).toInt() > 0)
            return true; // 已经初始化过（幂等）
    }

    if (!database.transaction()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法开启数据库事务：") + database.lastError().text();
        return false;
    }

    QString insertError;
    const auto fail = [&](const QString &message) {
        database.rollback();
        if (errorMessage)
            *errorMessage = message;
        return false;
    };
    const auto insertRow = [&](QSqlQuery &query, const QString &sql,
                               const QVector<QVariant> &values) {
        if (!query.prepare(sql)) {
            insertError = query.lastError().text();
            return false;
        }
        for (const QVariant &value : values)
            query.addBindValue(value);
        if (!query.exec()) {
            insertError = query.lastError().text();
            return false;
        }
        return true;
    };

    if (rosterNames().size() != kRosterSize)
        return fail(QStringLiteral("种子名单人数不是 28"));
    if (latestSeats().size() != kTotalSeats)
        return fail(QStringLiteral("最新场座位数不是 25"));

    const QVector<SessionSeed> seeds = buildSessionSeeds();
    if (seeds.size() != kTotalSessions)
        return fail(QStringLiteral("种子场次数不是 30"));

    // ---- 用户 ----
    const QString now = auth::currentIsoString();
    struct UserSeed { const char *username; const char *password; const char *displayName; const char *role; };
    const UserSeed users[] = {
        {"teacher", "Class@2026", "王老师", "teacher"},
        {"admin", "Admin@2026", "管理员", "admin"},
    };
    {
        QSqlQuery query(database);
        const QString sql = QStringLiteral(
            "INSERT INTO users (username, password_hash, salt, iterations, display_name, role, created_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?)");
        for (const UserSeed &user : users) {
            const auth::PasswordDigest digest = auth::hashPassword(QString::fromLatin1(user.password));
            if (!insertRow(query, sql,
                           {QString::fromLatin1(user.username),
                            digest.hashHex,
                            digest.saltHex,
                            digest.iterations,
                            QString::fromUtf8(user.displayName),
                            QString::fromLatin1(user.role),
                            now})) {
                return fail(QStringLiteral("写入种子用户失败：") + insertError);
            }
        }
    }

    // ---- 学生（学号 2024010101 起递增） ----
    QVector<qint64> studentIds;
    studentIds.reserve(kRosterSize);
    {
        QSqlQuery query(database);
        const QString sql = QStringLiteral(
            "INSERT INTO students (student_no, name) VALUES (?, ?)");
        for (int i = 0; i < rosterNames().size(); ++i) {
            const QString studentNo = QString::number(2024010101LL + i);
            if (!insertRow(query, sql, {studentNo, rosterNames().at(i)}))
                return fail(QStringLiteral("写入种子学生失败：") + insertError);
            studentIds.append(query.lastInsertId().toLongLong());
        }
    }

    // ---- 场次 + 出勤记录 ----
    QVector<qint64> sessionIds;
    QVector<QVector<QString>> sessionStatuses;
    sessionIds.reserve(seeds.size());
    sessionStatuses.reserve(seeds.size());
    {
        const QVector<StudentProfile> profiles = buildStudentProfiles();
        QSqlQuery sessionQuery(database);
        QSqlQuery attendanceQuery(database);
        const QString sessionSql = QStringLiteral(
            "INSERT INTO checkin_sessions "
            "(date, course, total, present, late, early, absent, leave_count, rate, avg_time, weekday, realtime) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
        const QString attendanceSql = QStringLiteral(
            "INSERT INTO attendance_records (session_id, student_id, status) VALUES (?, ?, ?)");

        for (int index = 0; index < seeds.size(); ++index) {
            const SessionSeed &seed = seeds.at(index);
            if (seed.present + seed.late + seed.early + seed.absent + seed.leave != seed.total)
                return fail(QStringLiteral("种子场次统计不自洽：") + seed.isoDate);

            if (!insertRow(sessionQuery, sessionSql,
                           {seed.isoDate,
                            seed.course,
                            seed.total,
                            seed.present,
                            seed.late,
                            seed.early,
                            seed.absent,
                            seed.leave,
                            seed.rate,
                            seed.avgTime,
                            seed.weekday,
                            seed.realtime ? 1 : 0})) {
                return fail(QStringLiteral("写入种子场次失败：") + insertError);
            }
            const qint64 sessionId = sessionQuery.lastInsertId().toLongLong();
            sessionIds.append(sessionId);

            const QVector<QString> statuses = (index == seeds.size() - 1)
                ? buildLatestStatuses()
                : assignStatuses(seed, index, profiles);
            if (!statusesMatch(statuses, seed))
                return fail(QStringLiteral("种子出勤记录与场次统计不一致：") + seed.isoDate);
            sessionStatuses.append(statuses);

            for (int i = 0; i < statuses.size(); ++i) {
                if (!insertRow(attendanceQuery, attendanceSql,
                               {sessionId, studentIds.at(i), statuses.at(i)})) {
                    return fail(QStringLiteral("写入种子出勤记录失败：") + insertError);
                }
            }
        }
    }

    // ---- 最新场座位接龙（25 人到场） ----
    {
        const qint64 latestSessionId = sessionIds.last();
        const QVector<QString> &latestStatuses = sessionStatuses.last();
        QSqlQuery query(database);
        const QString sql = QStringLiteral(
            "INSERT INTO session_seats (session_id, student_id, col, row, note) VALUES (?, ?, ?, ?, ?)");
        for (const SeatSeed &seat : latestSeats()) {
            const QString name = QString::fromUtf8(seat.name);
            const int studentIndex = rosterNames().indexOf(name);
            if (studentIndex < 0)
                return fail(QStringLiteral("座位名单中的学生不存在：") + name);
            if (latestStatuses.at(studentIndex) == QLatin1String("leave"))
                return fail(QStringLiteral("请假学生不应有座位记录：") + name);
            const QVariant note = seat.note
                ? QVariant(QString::fromUtf8(seat.note))
                : QVariant();
            if (!insertRow(query, sql,
                           {latestSessionId, studentIds.at(studentIndex),
                            seat.col, seat.row, note})) {
                return fail(QStringLiteral("写入种子座位失败：") + insertError);
            }
        }
    }

    if (!database.commit()) {
        const QString commitError = database.lastError().text();
        database.rollback();
        if (errorMessage)
            *errorMessage = QStringLiteral("提交种子数据失败：") + commitError;
        return false;
    }

    qInfo() << "db: seed data created -"
            << "users:" << 2
            << "students:" << kRosterSize
            << "sessions:" << kTotalSessions
            << "attendance:" << (kTotalSessions * kRosterSize)
            << "seats:" << kTotalSeats;
    return true;
}

} // namespace ov
