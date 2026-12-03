#include "service/admin_service.h"

#include <QDate>
#include <QRegularExpression>

namespace ov {

namespace {

/// 控制台没有登录用户，审计统一记成 console
const QString kConsoleUser = QStringLiteral("console");

bool requireText(const QString &value, int maxLength, const QString &field, QString *error)
{
    const QString trimmed = value.trimmed();
    if (trimmed.isEmpty()) {
        if (error)
            *error = field + QStringLiteral("不能为空");
        return false;
    }
    if (trimmed.size() > maxLength) {
        if (error)
            *error = field + QStringLiteral("过长（最多 %1 字）").arg(maxLength);
        return false;
    }
    return true;
}

} // namespace

AdminService::AdminService(Repository &repository)
    : m_repository(repository)
{
}

void AdminService::audit(const QString &action, const QString &detail)
{
    QString ignored;
    // 审计失败不影响主流程
    m_repository.appendAudit(0, kConsoleUser, action, detail, QStringLiteral("console"), &ignored);
}

// ======================= 学生 =======================

bool AdminService::validateStudent(const StudentRow &row, QString *error) const
{
    if (!requireText(row.studentNo, 32, QStringLiteral("学号"), error))
        return false;
    if (!requireText(row.name, 32, QStringLiteral("姓名"), error))
        return false;
    static const QRegularExpression digits(QStringLiteral("^[0-9A-Za-z_-]+$"));
    if (!digits.match(row.studentNo.trimmed()).hasMatch()) {
        if (error)
            *error = QStringLiteral("学号只能包含数字/字母/下划线/短横线");
        return false;
    }
    return true;
}

bool AdminService::createStudent(const StudentRow &row, qint64 *newId, QString *error)
{
    if (!validateStudent(row, error))
        return false;
    if (!m_repository.createStudent(row, newId, error))
        return false;
    audit(QStringLiteral("console.student.create"),
          QStringLiteral("新增学生 %1（%2）").arg(row.name, row.studentNo));
    return true;
}

bool AdminService::updateStudent(const StudentRow &row, QString *error)
{
    if (!validateStudent(row, error))
        return false;
    if (!m_repository.updateStudent(row, error))
        return false;
    audit(QStringLiteral("console.student.update"),
          QStringLiteral("修改学生 %1（%2）").arg(row.name, row.studentNo));
    return true;
}

bool AdminService::deleteStudent(qint64 id, QString *error)
{
    StudentRow row;
    const bool found = m_repository.studentById(id, &row, nullptr);
    if (!m_repository.deleteStudent(id, error))
        return false;
    audit(QStringLiteral("console.student.delete"),
          found ? QStringLiteral("删除学生 %1（%2）").arg(row.name, row.studentNo)
                : QStringLiteral("删除学生 #%1").arg(id));
    return true;
}

// ======================= 场次 =======================

bool AdminService::createSession(const QString &date, const QString &course, const QString &avgTime,
                                 const QString &initialStatus, SessionRow *created, QString *error)
{
    const QString trimmedDate = date.trimmed();
    const QDate parsed = QDate::fromString(trimmedDate, QStringLiteral("yyyy-MM-dd"));
    if (!parsed.isValid()) {
        if (error)
            *error = QStringLiteral("日期格式应为 yyyy-MM-dd");
        return false;
    }
    if (!requireText(course, 64, QStringLiteral("课程"), error))
        return false;
    if (!m_repository.createSession(trimmedDate, course.trimmed(), avgTime, initialStatus, created,
                                    error))
        return false;
    audit(QStringLiteral("console.session.create"),
          QStringLiteral("新建场次 %1 · %2").arg(trimmedDate, course.trimmed()));
    return true;
}

bool AdminService::updateSession(const SessionRow &row, QString *error)
{
    if (!requireText(row.course, 64, QStringLiteral("课程"), error))
        return false;
    if (!m_repository.updateSession(row, error))
        return false;
    audit(QStringLiteral("console.session.update"),
          QStringLiteral("修改场次 #%1 %2 · %3").arg(row.id).arg(row.date, row.course));
    return true;
}

bool AdminService::deleteSession(qint64 id, QString *error)
{
    if (!m_repository.deleteSession(id, error))
        return false;
    audit(QStringLiteral("console.session.delete"), QStringLiteral("删除场次 #%1").arg(id));
    return true;
}

// ======================= 用户 =======================

bool AdminService::validateUser(const UserRow &row, const QString &password, QString *error) const
{
    if (!requireText(row.username, 64, QStringLiteral("用户名"), error))
        return false;
    static const QRegularExpression namePattern(QStringLiteral("^[A-Za-z0-9_.-]{2,64}$"));
    if (!namePattern.match(row.username.trimmed()).hasMatch()) {
        if (error)
            *error = QStringLiteral("用户名只能是 2-64 位字母、数字、下划线、点或短横线");
        return false;
    }
    if (!password.isEmpty() && password.size() < 6) {
        if (error)
            *error = QStringLiteral("密码至少 6 位");
        return false;
    }
    if (row.role != QLatin1String("admin") && row.role != QLatin1String("student")) {
        if (error)
            *error = QStringLiteral("角色只能是 admin 或 student");
        return false;
    }
    return true;
}

bool AdminService::createUser(const UserRow &row, const QString &password, qint64 *newId,
                              QString *error)
{
    if (password.isEmpty()) {
        if (error)
            *error = QStringLiteral("新用户必须设置密码");
        return false;
    }
    if (!validateUser(row, password, error))
        return false;
    if (!m_repository.createUser(row, password, newId, error))
        return false;
    audit(QStringLiteral("console.user.create"),
          QStringLiteral("新增用户 %1（%2）").arg(row.username, row.role));
    return true;
}

bool AdminService::updateUser(const UserRow &row, QString *error)
{
    if (!validateUser(row, QString(), error))
        return false;
    if (!m_repository.updateUser(row, error))
        return false;
    audit(QStringLiteral("console.user.update"), QStringLiteral("修改用户 %1").arg(row.username));
    return true;
}

bool AdminService::setUserPassword(qint64 id, const QString &password, QString *error)
{
    if (password.size() < 6) {
        if (error)
            *error = QStringLiteral("密码至少 6 位");
        return false;
    }
    if (!m_repository.setUserPassword(id, password, error))
        return false;
    audit(QStringLiteral("console.user.password"), QStringLiteral("重置用户 #%1 密码").arg(id));
    return true;
}

bool AdminService::deleteUser(qint64 id, QString *error)
{
    if (!m_repository.deleteUser(id, error))
        return false;
    audit(QStringLiteral("console.user.delete"), QStringLiteral("删除用户 #%1").arg(id));
    return true;
}

} // namespace ov
