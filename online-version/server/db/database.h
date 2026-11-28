#pragma once

#include <QSqlDatabase>
#include <QString>

namespace ov {

/// SQLite 数据库封装：负责连接、建表迁移、首次启动种子数据。
/// 本文件归后端数据 Agent 所有，可在保持以下公开接口不变的前提下扩展查询方法。
class Database {
public:
    Database();
    ~Database();

    Database(const Database &) = delete;
    Database &operator=(const Database &) = delete;

    /// 打开（必要时创建）SQLite 数据库，执行建表迁移与种子初始化。
    bool open(const QString &filePath, QString *errorMessage = nullptr);
    void close();
    bool isOpen() const;

    QString filePath() const { return m_filePath; }
    QSqlDatabase connection() const;

private:
    /// 连接级 PRAGMA（foreign_keys / WAL / busy_timeout）。
    bool configureConnection(QString *errorMessage);
    /// 建表与索引（CREATE TABLE IF NOT EXISTS，可重复执行）。
    bool createSchema(QString *errorMessage);
    /// 首次建库时写入种子数据；已有 users 数据则跳过（幂等）。
    bool seedInitialData(QString *errorMessage);

    QString m_connectionName;
    QString m_filePath;
};

} // namespace ov
