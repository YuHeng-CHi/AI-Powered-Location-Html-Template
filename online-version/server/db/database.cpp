// ============================================================
// db/database.cpp
// 职责：数据访问层：SQL 与仓储实现（一律参数绑定，禁止拼接用户数据）
// 约定：所有用户输入走 addBindValue；动态表名/列名必须先过白名单再 quoteIdentifier
// ============================================================
#include "database.h"

#include "auth/password.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>
#include <QVariant>

// ============================================================
// 连接生命周期、PRAGMA、备份。
// 建表/迁移见 schema.cpp，种子数据见 seed.cpp。
// ============================================================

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
        || !seedInitialData(errorMessage) || !ensureDefaultSettings(errorMessage)) {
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


bool Database::ensureDefaultSettings(QString *errorMessage)
{
    QSqlDatabase database = connection();
    const QVector<QPair<QString, QString>> defaults = {
        {QStringLiteral("class.name"), QStringLiteral("早八线代班")},
        {QStringLiteral("class.term"), QStringLiteral("2026 秋季学期")},
        {QStringLiteral("class.course"), QStringLiteral("线性代数")},
        {QStringLiteral("class.timeLabel"), QStringLiteral("早八 · 08:00 接龙")},
        {QStringLiteral("site.title"), QStringLiteral("课堂签到小助手")},
        {QStringLiteral("site.organization"), QStringLiteral("")},
    };

    QSqlQuery query(database);
    if (!query.prepare(QStringLiteral(
            "INSERT OR IGNORE INTO settings (key, value) VALUES (?, ?)"))) {
        if (errorMessage)
            *errorMessage = QStringLiteral("准备写入默认设置失败：") + query.lastError().text();
        return false;
    }
    for (const auto &item : defaults) {
        query.addBindValue(item.first);
        query.addBindValue(item.second);
        if (!query.exec()) {
            if (errorMessage)
                *errorMessage = QStringLiteral("写入默认设置失败：") + query.lastError().text();
            return false;
        }
        query.finish();
    }
    return true;
}

QString Database::setting(const QString &key, const QString &fallback) const
{
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("SELECT value FROM settings WHERE key = ?"));
    query.addBindValue(key);
    if (!query.exec() || !query.next())
        return fallback;
    const QString value = query.value(0).toString();
    return value.isEmpty() ? fallback : value;
}

bool Database::backupTo(const QString &targetPath, QString *errorMessage)
{
    if (targetPath.trimmed().isEmpty()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("备份路径为空");
        return false;
    }
    const QString absolute = QFileInfo(targetPath).absoluteFilePath();
    if (!QDir().mkpath(QFileInfo(absolute).absolutePath())) {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法创建备份目录：") + QFileInfo(absolute).absolutePath();
        return false;
    }

    QSqlQuery query(connection());
    // VACUUM INTO 生成一致性快照；参数化的文件名在 SQLite 中不被接受，故手工转义单引号。
    QString escaped = absolute;
    escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
    if (!query.exec(QStringLiteral("VACUUM INTO '%1'").arg(escaped))) {
        if (errorMessage)
            *errorMessage = QStringLiteral("备份失败：") + query.lastError().text();
        return false;
    }
    return true;
}


} // namespace ov
