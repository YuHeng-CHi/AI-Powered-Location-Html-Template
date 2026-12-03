// ============================================================
// ui/data_pages.h
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#pragma once

#include "db/repository.h"
#include "service/admin_service.h"

#include <memory>

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace ov::ui {

/// 学生名单：增删改查 + CSV 导入导出。
class StudentsPage : public QWidget {
    Q_OBJECT
public:
    explicit StudentsPage(QWidget *parent = nullptr);

    void setRepository(Repository *repository);
    /// 全量刷新（清空重建，用于切换页面/手动刷新）
    void refresh();
    /// 自动刷新：数据没变就什么都不做，变了才重建并保留选中行与滚动位置
    void refreshLive();

private slots:
    void onAdd();
    void onEdit();
    void onDelete();
    void onSearch();
    void onImport();
    void onExport();

private:
    qint64 selectedId() const;
    void reload(bool keepView);

    Repository *m_repository = nullptr;
    std::unique_ptr<AdminService> m_admin;
    QTableWidget *m_table = nullptr;
    QLineEdit *m_search = nullptr;
    QLabel *m_info = nullptr;
    QVector<StudentRow> m_rows;
};

/// 考勤场次：新建/编辑/删除、进入考勤录入、CSV 导入导出。
class SessionsPage : public QWidget {
    Q_OBJECT
public:
    explicit SessionsPage(QWidget *parent = nullptr);

    void setRepository(Repository *repository);
    /// 全量刷新（清空重建，用于切换页面/手动刷新）
    void refresh();
    /// 自动刷新：数据没变就什么都不做，变了才重建并保留选中行与滚动位置
    void refreshLive();

signals:
    void attendanceRequested(qint64 sessionId);

private slots:
    void onAdd();
    void onEdit();
    void onDelete();
    void onEnterAttendance();
    void onImport();
    void onExport();
    void onPrevPage();
    void onNextPage();

private:
    int selectedRow() const;
    void reload(bool keepView);

    Repository *m_repository = nullptr;
    std::unique_ptr<AdminService> m_admin;
    QTableWidget *m_table = nullptr;
    QLabel *m_info = nullptr;
    QVector<SessionRow> m_rows;
    int m_offset = 0;
    int m_limit = 50;
    int m_total = 0;
};

/// 考勤录入：选择场次后逐人标记状态，保存后自动重算场次统计。
class AttendancePage : public QWidget {
    Q_OBJECT
public:
    explicit AttendancePage(QWidget *parent = nullptr);

    void setRepository(Repository *repository);
    void reloadSessions();
    void selectSession(qint64 sessionId);
    /// 自动刷新：场次下拉与考勤明细按需更新；有未保存修改时只提示、不重建表格
    void refreshLive();
    /// 当前是否有未保存的修改（自动刷新据此保护用户输入）
    bool isDirty() const { return m_dirty; }

private slots:
    void onSessionChanged();
    void onSave();
    void onMarkAll(int statusIndex);

private:
    void loadAttendance(qint64 sessionId, bool keepView = false);
    void rebuildTable(bool keepView);
    void rebuildSessionCombo();
    void refreshMeta();

    Repository *m_repository = nullptr;
    QComboBox *m_session = nullptr;
    QTableWidget *m_table = nullptr;
    QLabel *m_meta = nullptr;
    QPushButton *m_save = nullptr;
    QVector<AttendanceRow> m_rows;
    QVector<SessionRow> m_sessions;
    qint64 m_sessionId = 0;
    bool m_dirty = false;
};

/// 后台用户：新增/编辑/重置密码/删除。
class UsersPage : public QWidget {
    Q_OBJECT
public:
    explicit UsersPage(QWidget *parent = nullptr);

    void setRepository(Repository *repository);
    /// 全量刷新（清空重建，用于切换页面/手动刷新）
    void refresh();
    /// 自动刷新：数据没变就什么都不做，变了才重建并保留选中行与滚动位置
    void refreshLive();
    void setCurrentUserId(qint64 id) { m_currentUserId = id; }

private slots:
    void onAdd();
    void onEdit();
    void onResetPassword();
    void onDelete();

private:
    qint64 selectedId() const;
    void reload(bool keepView);

    Repository *m_repository = nullptr;
    std::unique_ptr<AdminService> m_admin;
    QTableWidget *m_table = nullptr;
    QLabel *m_info = nullptr;
    QVector<UserRow> m_rows;
    qint64 m_currentUserId = 0;
};

} // namespace ov::ui
