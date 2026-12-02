// ============================================================
// db/repository.cpp
// 职责：数据访问层：SQL 与仓储实现（一律参数绑定，禁止拼接用户数据）
// 约定：所有用户输入走 addBindValue；动态表名/列名必须先过白名单再 quoteIdentifier
// ============================================================
#include "repository.h"
#include "repository_detail.h"

#include "auth/password.h"
#include "db/database.h"

#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QVariant>

#include <algorithm>
#include <cmath>

namespace ov {

using namespace detail;


// ============================================================
// Repository 的骨架：连接获取。其余实现在 repository_*.cpp 中按聚合拆分。
// ============================================================

Repository::Repository(Database &database)
    : m_database(database)
{
}

QSqlDatabase Repository::connection() const
{
    return m_database.connection();
}

} // namespace ov
