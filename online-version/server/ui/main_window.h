// ============================================================
// ui/main_window.h
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#pragma once

#include "domain/models.h"
#include "core/config.h"

#include <QMainWindow>

class QComboBox;
class QProcess;
class QTableWidget;
class QCloseEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QSpinBox;
class QStackedWidget;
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

    // 侧边导航行号（扁平结构：9 个入口，无嵌套页签）
    enum NavRow {
        RowOverview = 0,
        RowSessions,
        RowAttendance,
        RowWps,
        RowStudents,
        RowUsers,
        RowDatabase,
        RowLogs,
        RowSettings,
    };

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
    /// WPS 推送：一键起 cpolar 隧道并生成回调地址
    void onStopWpsTunnel();
    void onCopyWpsUrl();
    void refreshWpsForms();
    void onAddWpsForm();
    void saveWpsFormRow(qint64 id, const QString &name, qint64 targetSessionId);
    void clearWpsTarget(qint64 id);
    void copyWpsPath(qint64 id);
    void deleteWpsFormRow(qint64 id);
    void showStagingDialog();
    void onAdmitStaging(const StagingRow &row);
    void onOpenAttendance(qint64 sessionId);
    void updateStatusBar();
    /// 定时把当前页面刷新到最新（网页/手机/隧道推送写库后，控制台不再需要手动点刷新）
    void onAutoRefreshTick();

private:
    void buildUi(const AppSettings &settings);
    /// 按「本地测试 / 公网审核」档位填好地址、端口与站点模式。
    /// applyDefaults=false 时只更新提示文案（启动时用：不要覆盖上次保存的端口）。
    void applyProfile(const QString &profile, bool applyDefaults = true);
    QString currentProfile() const;
    QWidget *buildOverviewPage();
    QWidget *buildSettingsPage();
    QWidget *buildWpsPage();
    /// 把库里的班级信息/访问码/默认状态重新读进设置页
    /// （切到设置页时调用；不参与 3 秒轮询，避免覆盖正在输入的内容）
    void reloadSettingsFields();
    QWidget *m_settingsPage = nullptr;
    QWidget *m_wpsPage = nullptr;
    void wireController();
    void refreshAllPages();
    /// 只刷新当前可见页面（3 秒一次）
    void refreshCurrentPage();
    /// 开/关自动刷新（状态栏开关）
    void setAutoRefreshEnabled(bool enabled);
    /// WPS 页：只更新待归档数字与池子标签，不打断正在编辑的名称/定向下拉
    void refreshWpsFormsLive();
    /// 「暂存池 N 条待处理」标签（不依赖 WPS 页是否可见）
    void updateWpsPoolLabel();
    QString serviceUrl() const;

    AppPaths m_paths;
    ServiceController *m_controller = nullptr;

    // 侧边导航 + 堆叠页面
    QListWidget *m_nav = nullptr;
    QStackedWidget *m_stack = nullptr;
    QLineEdit *m_hostEdit = nullptr;
    QSpinBox *m_portSpin = nullptr;
    QComboBox *m_profileBox = nullptr;
    QLabel *m_profileHint = nullptr;
    QPushButton *m_startButton = nullptr;  ///< 启动/停止二合一：按当前服务状态切换文案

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
    QLineEdit *m_accessCode = nullptr;
    QComboBox *m_siteModeBox = nullptr;
    QComboBox *m_seedStatusBox = nullptr;

    // WPS 表单推送（cpolar 隧道）
    QProcess *m_tunnel = nullptr;
    QLabel *m_wpsStatus = nullptr;
    QLineEdit *m_wpsUrl = nullptr;
    QPushButton *m_wpsStart = nullptr;
    QPushButton *m_wpsStop = nullptr;
    QString m_wpsToken;
    QString m_wpsBase;          ///< 当前公网隧道域名，如 https://xxx.cpolar.cn
    bool m_wpsPendingCreate = false;  ///< 隧道就绪后要自动执行「新建表单」
    bool m_wpsPopulating = false;     ///< 表格灌数据时屏蔽回写
    QLabel *m_wpsTunnelLabel = nullptr;
    QLabel *m_wpsStagingLabel = nullptr;
    void startTunnel(bool forNewForm);
    /// 查询本机已有 cpolar 隧道：地址列表（空表示没有）
    QVector<QPair<QString, QString>> queryTunnels();
    void closeTunnelsDialog();
    QTableWidget *m_wpsTable = nullptr;
    QLabel *m_wpsInfo = nullptr;
    /// 「表单 + 场次」的结构签名：自动刷新用它判断 WPS 页的下拉列表是否过期
    QString m_wpsStructureSig;

    // 状态栏
    QLabel *m_statusService = nullptr;
    QLabel *m_statusRequests = nullptr;
    QLabel *m_statusDb = nullptr;
    QLabel *m_statusRefresh = nullptr;
    QToolButton *m_autoRefreshButton = nullptr;
    class QTimer *m_statusTimer = nullptr;

    // 自动刷新（默认 3 秒一次，只刷当前页；可在状态栏里关掉）
    class QTimer *m_autoRefresh = nullptr;
    bool m_autoRefreshEnabled = true;
};

} // namespace ov::ui
