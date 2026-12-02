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
