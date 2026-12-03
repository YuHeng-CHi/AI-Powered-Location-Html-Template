// ============================================================
// ui/page_users.cpp
// 职责：Qt 页面：users 标签页
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#include "data_pages.h"
#include "page_common.h"

#include "dialogs.h"
#include "theme.h"

#include <QComboBox>
#include <QDate>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollBar>
#include <QTableWidget>
#include <QVBoxLayout>

// 本文件：后台用户页（UsersPage）
using namespace ov::ui::page;

namespace ov::ui {

namespace {

/// 自动刷新用：账号行是否完全一致（含最近登录时间）
bool sameRows(const QVector<UserRow> &left, const QVector<UserRow> &right)
{
    if (left.size() != right.size())
        return false;
    for (int i = 0; i < left.size(); ++i) {
        const UserRow &a = left.at(i);
        const UserRow &b = right.at(i);
        if (a.id != b.id || a.username != b.username || a.displayName != b.displayName
            || a.role != b.role || a.studentId != b.studentId || a.createdAt != b.createdAt
            || a.lastLoginAt != b.lastLoginAt)
            return false;
    }
    return true;
}

} // namespace

// ============================================================
// 后台用户
// ============================================================

UsersPage::UsersPage(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *toolbar = new QHBoxLayout;
    toolbar->setSpacing(8);
    auto *addBtn = new QPushButton(QStringLiteral("新增用户"), this);
    addBtn->setObjectName(QStringLiteral("primary"));
    auto *editBtn = new QPushButton(QStringLiteral("编辑"), this);
    auto *pwdBtn = new QPushButton(QStringLiteral("重置密码"), this);
    auto *deleteBtn = new QPushButton(QStringLiteral("删除"), this);
    deleteBtn->setObjectName(QStringLiteral("danger"));
    for (QPushButton *button : {addBtn, editBtn, pwdBtn, deleteBtn})
        toolbar->addWidget(button);
    toolbar->addStretch(1);
    layout->addLayout(toolbar);

    m_table = new QTableWidget(this);
    prepareTable(m_table, {QStringLiteral("用户名"), QStringLiteral("显示名"), QStringLiteral("角色"),
                           QStringLiteral("创建时间"), QStringLiteral("最后登录")});
    layout->addWidget(m_table, 1);

    m_info = new QLabel(this);
    m_info->setObjectName(QStringLiteral("hint"));
    layout->addWidget(m_info);

    connect(addBtn, &QPushButton::clicked, this, &UsersPage::onAdd);
    connect(editBtn, &QPushButton::clicked, this, &UsersPage::onEdit);
    connect(pwdBtn, &QPushButton::clicked, this, &UsersPage::onResetPassword);
    connect(deleteBtn, &QPushButton::clicked, this, &UsersPage::onDelete);
    connect(m_table, &QTableWidget::doubleClicked, this, &UsersPage::onEdit);
}

void UsersPage::setRepository(Repository *repository)
{
    m_repository = repository;
    m_admin = repository ? std::make_unique<AdminService>(*repository) : nullptr;
    refresh();
}

void UsersPage::refresh()
{
    reload(false);
}

void UsersPage::refreshLive()
{
    reload(true);
}

void UsersPage::reload(bool keepView)
{
    if (!m_repository) {
        m_rows.clear();
        m_table->setRowCount(0);
        m_info->setText(QStringLiteral("数据库未打开"));
        return;
    }

    QVector<UserRow> fresh;
    QString error;
    if (!m_repository->listUsers(&fresh, &error)) {
        if (!keepView)
            m_info->setText(QStringLiteral("读取失败：") + error);
        return;
    }
    if (keepView && sameRows(fresh, m_rows))
        return;   // 没人登录/注册：不重建表格，保住选中行

    const qint64 keepId = keepView ? selectedId() : 0;
    QScrollBar *bar = m_table->verticalScrollBar();
    const int scroll = keepView ? bar->value() : 0;

    m_rows = fresh;
    m_table->setRowCount(m_rows.size());
    for (int i = 0; i < m_rows.size(); ++i) {
        const UserRow &row = m_rows.at(i);
        m_table->setItem(i, 0, makeItem(row.username));
        m_table->setItem(i, 1, makeItem(row.displayName));
        m_table->setItem(i, 2, makeItem(row.role));
        m_table->setItem(i, 3, makeItem(row.createdAt));
        m_table->setItem(i, 4, makeItem(row.lastLoginAt.isEmpty() ? QStringLiteral("—")
                                                                 : row.lastLoginAt));
    }
    m_table->resizeColumnsToContents();

    if (keepId > 0) {
        for (int i = 0; i < m_rows.size(); ++i) {
            if (m_rows.at(i).id == keepId) {
                m_table->selectRow(i);
                break;
            }
        }
    }
    if (keepView)
        bar->setValue(scroll);

    m_info->setText(QStringLiteral("共 %1 个账号 · 双击行可编辑").arg(m_rows.size()));
}

qint64 UsersPage::selectedId() const
{
    const int index = m_table->currentRow();
    if (index < 0 || index >= m_rows.size())
        return 0;
    return m_rows.at(index).id;
}

void UsersPage::onAdd()
{
    if (!m_repository)
        return;
    FormDialog dialog(QStringLiteral("新增用户"),
                      QStringLiteral("密码至少 8 位；创建后请告知使用者并尽快自行修改"), {
                          {QStringLiteral("username"), QStringLiteral("用户名"), QString(),
                           QStringLiteral("例如 zhangsan")},
                          {QStringLiteral("displayName"), QStringLiteral("显示名"), QString(),
                           QStringLiteral("例如 王老师")},
                          {QStringLiteral("role"), QStringLiteral("角色"),
                           QStringLiteral("student"), QString(),
                           {QStringLiteral("student"), QStringLiteral("admin")}},
                          {QStringLiteral("password"), QStringLiteral("初始密码"), QString(),
                           QStringLiteral("至少 8 位"), {}, true},
                      }, this);

    while (dialog.exec() == QDialog::Accepted) {
        UserRow row;
        row.username = dialog.value(QStringLiteral("username")).trimmed();
        row.displayName = dialog.value(QStringLiteral("displayName")).trimmed();
        row.role = dialog.value(QStringLiteral("role"));
        const QString password = dialog.value(QStringLiteral("password"));
        if (password.size() < 8) {
            dialog.setError(QStringLiteral("密码至少 8 位"));
            continue;
        }
        QString error;
        qint64 newId = 0;
        if (!m_admin->createUser(row, password, &newId, &error)) {
            dialog.setError(error);
            continue;
        }
        refresh();
        return;
    }
}

void UsersPage::onEdit()
{
    if (!m_repository)
        return;
    const int index = m_table->currentRow();
    if (index < 0 || index >= m_rows.size())
        return;
    UserRow row = m_rows.at(index);

    FormDialog dialog(QStringLiteral("编辑用户"), QStringLiteral("用户名不可修改"), {
                          {QStringLiteral("username"), QStringLiteral("用户名"), row.username,
                           QString(), {}, false, true},
                          {QStringLiteral("displayName"), QStringLiteral("显示名"), row.displayName,
                           QString()},
                          {QStringLiteral("role"), QStringLiteral("角色"), row.role, QString(),
                           {QStringLiteral("student"), QStringLiteral("admin")}},
                      }, this);

    while (dialog.exec() == QDialog::Accepted) {
        const QString role = dialog.value(QStringLiteral("role"));
        row.displayName = dialog.value(QStringLiteral("displayName")).trimmed();

        QString error;
        if (row.role == QLatin1String("admin") && role != QLatin1String("admin")) {
            if (m_repository->countRole(QStringLiteral("admin"), &error) <= 1) {
                dialog.setError(QStringLiteral("至少需要保留一个管理员账号"));
                continue;
            }
        }
        row.role = role;
        if (!m_admin->updateUser(row, &error)) {
            dialog.setError(error);
            continue;
        }
        refresh();
        return;
    }
}

void UsersPage::onResetPassword()
{
    if (!m_repository)
        return;
    const int index = m_table->currentRow();
    if (index < 0 || index >= m_rows.size())
        return;
    const UserRow row = m_rows.at(index);

    FormDialog dialog(QStringLiteral("重置密码"),
                      QStringLiteral("为「%1」设置新密码，保存后该账号所有登录凭证立即失效")
                          .arg(row.username), {
                          {QStringLiteral("password"), QStringLiteral("新密码"), QString(),
                           QStringLiteral("至少 8 位"), {}, true},
                          {QStringLiteral("confirm"), QStringLiteral("确认新密码"), QString(),
                           QString(), {}, true},
                      }, this);

    while (dialog.exec() == QDialog::Accepted) {
        const QString password = dialog.value(QStringLiteral("password"));
        if (password.size() < 8) {
            dialog.setError(QStringLiteral("密码至少 8 位"));
            continue;
        }
        if (password != dialog.value(QStringLiteral("confirm"))) {
            dialog.setError(QStringLiteral("两次输入的密码不一致"));
            continue;
        }
        QString error;
        if (!m_admin->setUserPassword(row.id, password, &error)) {
            dialog.setError(error);
            continue;
        }
        refresh();
        notify(this, QStringLiteral("已重置"),
               QStringLiteral("「%1」的密码已更新").arg(row.username));
        return;
    }
}

void UsersPage::onDelete()
{
    if (!m_repository)
        return;
    const int index = m_table->currentRow();
    if (index < 0 || index >= m_rows.size())
        return;
    const UserRow row = m_rows.at(index);

    if (row.id == m_currentUserId) {
        notify(this, QStringLiteral("无法删除"), QStringLiteral("不能删除当前登录的账号"));
        return;
    }
    if (!confirm(this, QStringLiteral("删除用户"),
                 QStringLiteral("确定删除账号「%1」吗？该账号将无法再登录。").arg(row.username)))
        return;

    QString error;
    if (row.role == QLatin1String("admin")
        && m_repository->countRole(QStringLiteral("admin"), &error) <= 1) {
        notify(this, QStringLiteral("无法删除"), QStringLiteral("至少需要保留一个管理员账号"));
        return;
    }
    if (!m_admin->deleteUser(row.id, &error)) {
        notify(this, QStringLiteral("删除失败"), error);
        return;
    }
    refresh();
}

} // namespace ov::ui
