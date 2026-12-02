#pragma once

#include "core/config.h"

#include <QMainWindow>

class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTabWidget;
class QToolButton;
class QTreeWidget;
class QPushButton;

namespace ov::ui {

class ServiceController;
class LogPanel;
class DatabaseBrowser;
class StudentsPage;
class SessionsPage;
class AttendancePage;
class UsersPage;

/// 服务端控制台主窗口：一键启动、可视化日志、可视化数据库、以及后台管理的全部功能。
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const AppPaths &paths, const AppSettings &settings,
                        int startTab = 0, QWidget *parent = nullptr);
    ~MainWindow() override;

private slots:
    void startService();
    void stopService();
    void onServiceStateChanged(bool running);
    void onOpenBrowser();
    void onCopyAddress();
    void onBackup();
    void onPurgeTokens();
    void onSaveSettings();
    void onRefreshOverview();
    void onOpenAttendance(qint64 sessionId);
    void updateStatusBar();

private:
    void buildUi(const AppSettings &settings);
    /// 按「本地测试 / 公网审核」档位填好地址、端口与站点模式。
    void applyProfile(const QString &profile);
    QString currentProfile() const;
    QWidget *buildOverviewPage();
    QWidget *buildSettingsPage();
    void wireController();
    void refreshAllPages();
    QString serviceUrl() const;

    AppPaths m_paths;
    ServiceController *m_controller = nullptr;

    QTabWidget *m_tabs = nullptr;
    QLineEdit *m_hostEdit = nullptr;
    QSpinBox *m_portSpin = nullptr;
    QComboBox *m_profileBox = nullptr;
    QLabel *m_profileHint = nullptr;
    QPushButton *m_startButton = nullptr;
    QPushButton *m_stopButton = nullptr;

    LogPanel *m_logPanel = nullptr;

    // 总览
    QLabel *m_statStudents = nullptr;
    QLabel *m_statSessions = nullptr;
    QLabel *m_statRecords = nullptr;
    QLabel *m_statUsers = nullptr;
    QLabel *m_overviewLatest = nullptr;
    QLabel *m_overviewService = nullptr;

    // 各功能页
    DatabaseBrowser *m_databasePage = nullptr;
    StudentsPage *m_studentsPage = nullptr;
    SessionsPage *m_sessionsPage = nullptr;
    AttendancePage *m_attendancePage = nullptr;
    UsersPage *m_usersPage = nullptr;

    // 设置页
    QLineEdit *m_className = nullptr;
    QLineEdit *m_classTerm = nullptr;
    QLineEdit *m_classCourse = nullptr;
    QLineEdit *m_classTimeLabel = nullptr;
    QComboBox *m_siteModeBox = nullptr;

    // 状态栏
    QLabel *m_statusService = nullptr;
    QLabel *m_statusRequests = nullptr;
    QLabel *m_statusDb = nullptr;
    class QTimer *m_statusTimer = nullptr;
};

} // namespace ov::ui
