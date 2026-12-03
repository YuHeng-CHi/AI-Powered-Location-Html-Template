// ============================================================
// ui/main_window.cpp
// 职责：Qt 主窗口：五个标签页装配、WPS 隧道控制、暂存池与流入考勤
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#include "service/integration_service.h"
#include "service/checkin_service.h"
#include "main_window.h"

#include "api/api.h"
#include "auth/session.h"
#include "core/logging.h"
#include "core/runtime.h"
#include "database_browser.h"
#include "data_pages.h"
#include "db/database.h"
#include "db/repository.h"
#include "dialogs.h"
#include "log_panel.h"
#include "service_controller.h"
#include "theme.h"
#include "watchdog.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QInputDialog>
#include <QProcess>
#include <QJsonDocument>
#include <QEventLoop>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QNetworkAccessManager>
#include <QFormLayout>
#include <functional>
#include <QDialog>
#include <QHeaderView>
#include <QTableWidget>
#include <QStandardPaths>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QPushButton>
#include <QListWidget>
#include <QSpinBox>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabWidget>
#include <QCheckBox>
#include <QTime>
#include <QTimer>
#include <QToolButton>
#include <QScrollBar>
#include <QElapsedTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace ov::ui {

namespace {

QString localAddress(quint16 port)
{
    return QStringLiteral("http://127.0.0.1:%1/").arg(port);
}

/// 焦点是否在 root（含子控件）里：自动刷新据此跳过"用户正在这一屏操作"的情况。
bool focusInside(QWidget *root)
{
    for (QWidget *widget = QApplication::focusWidget(); widget; widget = widget->parentWidget()) {
        if (widget == root)
            return true;
    }
    return false;
}

/// 总览页的统计卡：标题 + 大号数字 + 说明。
QFrame *makeStatCard(const QString &title, const QString &hint, QLabel **valueLabel,
                     QWidget *parent)
{
    auto *card = new QFrame(parent);
    card->setObjectName(QStringLiteral("statCard"));
    card->setMinimumHeight(88);

    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 12, 16, 12);
    layout->setSpacing(2);

    auto *titleLabel = new QLabel(title, card);
    titleLabel->setObjectName(QStringLiteral("statTitle"));
    layout->addWidget(titleLabel);

    auto *value = new QLabel(QStringLiteral("—"), card);
    value->setObjectName(QStringLiteral("statValue"));
    layout->addWidget(value);

    auto *hintLabel = new QLabel(hint, card);
    hintLabel->setObjectName(QStringLiteral("statHint"));
    layout->addWidget(hintLabel);

    if (valueLabel)
        *valueLabel = value;
    return card;
}

} // namespace

MainWindow::MainWindow(const AppPaths &paths, const AppSettings &settings, int startTab,
                       QWidget *parent)
    : QMainWindow(parent)
    , m_paths(paths)
{
    setWindowTitle(QStringLiteral("课堂签到小助手 · 服务端控制台 v%1")
                       .arg(QString::fromLatin1(kAppVersion)));
    resize(1320, 880);

    m_controller = new ServiceController(paths, this);
    m_controller->setSiteMode(settings.siteMode);

    QString error;
    if (!m_controller->openDatabase(&error)) {
        QMessageBox::critical(this, QStringLiteral("数据库打开失败"),
                              error + QStringLiteral("\n\n请检查 data 目录权限，或用 --db 指定其他路径。"));
    }

    buildUi(settings);
    wireController();
    refreshAllPages();

    if (m_nav && m_stack) {
        // --tab 传进来的已经是侧边导航行号（main.cpp 负责名字/旧数字的换算）
        const int startRow = qBound(0, startTab, m_stack->count() - 1);
        if (startRow > 0)
            m_nav->setCurrentRow(startRow);
    }

    if (m_controller->databaseOpen() && settings.autoStartService) {
        startService();
    } else {
        qInfo().noquote() << "控制台已就绪：请点击「一键启动服务」开始对外提供访问";
    }

    m_statusTimer = new QTimer(this);
    m_statusTimer->setInterval(1000);
    connect(m_statusTimer, &QTimer::timeout, this, &MainWindow::updateStatusBar);
    m_statusTimer->start();

    // 数据自动刷新：网页/手机/隧道推送写库后，控制台自己会把当前页刷成最新。
    // 只刷「当前可见页」，不碰后台页，避免无谓的 SQL 与界面重排。
    m_autoRefresh = new QTimer(this);
    m_autoRefresh->setInterval(3000);
    connect(m_autoRefresh, &QTimer::timeout, this, &MainWindow::onAutoRefreshTick);
    m_autoRefresh->start();

    // 界面心跳：看门狗据此判断是否被卡住（详见 ui/watchdog.h）
    auto *heartbeat = new QTimer(this);
    heartbeat->setInterval(500);
    connect(heartbeat, &QTimer::timeout, this, []() { UiWatchdog::instance().beat(); });
    heartbeat->start();
    UiWatchdog::instance().beat();
    UiWatchdog::instance().start();
    updateStatusBar();

}

MainWindow::~MainWindow()
{
    UiWatchdog::instance().stop();
}

void MainWindow::buildUi(const AppSettings &settings)
{
    auto *central = new QWidget(this);
    auto *root = new QVBoxLayout(central);
    root->setContentsMargins(14, 12, 14, 8);
    root->setSpacing(10);

    // ---------------- 顶部工具条 ----------------
    auto *header = new QFrame(central);
    header->setObjectName(QStringLiteral("card"));
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(16, 10, 14, 10);
    headerLayout->setSpacing(10);

    auto *brand = new QLabel(QStringLiteral("🛠"), header);
    brand->setStyleSheet(QStringLiteral("font-size:20px;"));
    headerLayout->addWidget(brand);

    auto *titles = new QVBoxLayout;
    titles->setSpacing(0);
    auto *name = new QLabel(QStringLiteral("服务端控制台"), header);
    name->setStyleSheet(QStringLiteral("font-size:14px;font-weight:800;"));
    auto *sub = new QLabel(QStringLiteral("课堂签到小助手 · 正式发布版 v%1")
                               .arg(QString::fromLatin1(kAppVersion)), header);
    sub->setObjectName(QStringLiteral("hint"));
    titles->addWidget(name);
    titles->addWidget(sub);
    headerLayout->addLayout(titles);
    headerLayout->addSpacing(16);

    auto *profileLabel = new QLabel(QStringLiteral("模式"), header);
    profileLabel->setObjectName(QStringLiteral("hint"));
    m_profileBox = new QComboBox(header);
    m_profileBox->addItem(QStringLiteral("本地测试 · 签到网站"), QStringLiteral("local"));
    m_profileBox->addItem(QStringLiteral("公网审核 · 个人空间"), QStringLiteral("public"));
    m_profileBox->setFixedWidth(170);
    m_profileBox->setToolTip(
        QStringLiteral("本地测试：127.0.0.1:8080，完整签到应用，只有本机能访问。\n"
                       "公网审核：0.0.0.0:80，只开放个人空间 /space/。\n"
                       "两者端口不同，可以同时运行。"));
    headerLayout->addWidget(profileLabel);
    headerLayout->addWidget(m_profileBox);
    headerLayout->addSpacing(6);

    auto *hostLabel = new QLabel(QStringLiteral("地址"), header);
    hostLabel->setObjectName(QStringLiteral("hint"));
    m_hostEdit = new QLineEdit(settings.host, header);
    m_hostEdit->setFixedWidth(120);
    m_hostEdit->setToolTip(QStringLiteral("0.0.0.0 表示监听全部网卡（手机同 WiFi 可访问）"));

    auto *portLabel = new QLabel(QStringLiteral("端口"), header);
    portLabel->setObjectName(QStringLiteral("hint"));
    m_portSpin = new QSpinBox(header);
    m_portSpin->setRange(1, 65535);
    m_portSpin->setValue(settings.port);
    m_portSpin->setFixedWidth(104);

    headerLayout->addWidget(hostLabel);
    headerLayout->addWidget(m_hostEdit);
    headerLayout->addWidget(portLabel);
    headerLayout->addWidget(m_portSpin);
    headerLayout->addStretch(1);

    m_startButton = new QPushButton(QStringLiteral("▶  一键启动服务"), header);
    m_startButton->setObjectName(QStringLiteral("primary"));
    m_startButton->setMinimumHeight(34);
    auto *browseButton = new QPushButton(QStringLiteral("打开浏览器"), header);
    auto *copyButton = new QPushButton(QStringLiteral("复制地址"), header);
    headerLayout->addWidget(m_startButton);
    headerLayout->addWidget(browseButton);
    headerLayout->addWidget(copyButton);

    root->addWidget(header);

    // ---------------- 侧边导航 + 堆叠页面 ----------------
    // 扁平结构（v2.4 简化）：嵌套页签 -> 左侧一栏到底，任何页面一次点击直达
    //   看板 / 场次 / 考勤录入 / WPS 表单 / 学生 / 后台用户 / 数据库 / 运行日志 / 设置
    auto *body = new QHBoxLayout;
    body->setSpacing(10);

    m_nav = new QListWidget(central);
    m_nav->setObjectName(QStringLiteral("sideNav"));
    m_nav->setFixedWidth(152);

    m_stack = new QStackedWidget(central);

    const auto addPage = [this](const QString &navText, QWidget *page) {
        m_stack->addWidget(page);
        auto *item = new QListWidgetItem(navText, m_nav);
        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    };

    addPage(QStringLiteral("📊  看板"), buildOverviewPage());

    m_sessionsPage = new SessionsPage(m_stack);
    addPage(QStringLiteral("🗓  场次"), m_sessionsPage);

    m_attendancePage = new AttendancePage(m_stack);
    addPage(QStringLiteral("✍️  考勤录入"), m_attendancePage);

    m_wpsPage = buildWpsPage();
    addPage(QStringLiteral("📮  WPS 表单"), m_wpsPage);

    m_studentsPage = new StudentsPage(m_stack);
    addPage(QStringLiteral("🎓  学生"), m_studentsPage);

    m_usersPage = new UsersPage(m_stack);
    addPage(QStringLiteral("👤  后台用户"), m_usersPage);

    m_databasePage = new DatabaseBrowser(m_stack);
    addPage(QStringLiteral("🗄  数据库"), m_databasePage);

    m_logPanel = new LogPanel(m_stack);
    addPage(QStringLiteral("📜  运行日志"), m_logPanel);

    m_settingsPage = buildSettingsPage();
    addPage(QStringLiteral("⚙️  设置"), m_settingsPage);

    // 切页时立刻刷新目标页：切过去看到的就是最新数据，而不是上次进来时的快照
    connect(m_nav, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0)
            return;
        m_stack->setCurrentIndex(row);
        refreshCurrentPage();
        // 设置页是本地表单，只在进入时同步一次库里的值（不参与 3 秒轮询）
        if (row == RowSettings)
            reloadSettingsFields();
    });
    m_nav->setCurrentRow(RowOverview);

    body->addWidget(m_nav);
    body->addWidget(m_stack, 1);
    root->addLayout(body, 1);
    setCentralWidget(central);

    // ---------------- 状态栏 ----------------
    m_statusService = new QLabel(this);
    m_statusRequests = new QLabel(this);
    m_statusDb = new QLabel(this);
    statusBar()->addWidget(m_statusService);
    statusBar()->addWidget(new QLabel(QStringLiteral("   "), this));
    statusBar()->addWidget(m_statusRequests);

    // 自动刷新开关 + 最近一次更新时间：出问题时能一眼看出数据是不是新的
    m_statusRefresh = new QLabel(QStringLiteral("自动刷新 · 3 秒"), this);
    m_statusRefresh->setObjectName(QStringLiteral("hint"));
    m_autoRefreshButton = new QToolButton(this);
    m_autoRefreshButton->setText(QStringLiteral("⟳ 自动刷新"));
    m_autoRefreshButton->setCheckable(true);
    m_autoRefreshButton->setChecked(true);
    m_autoRefreshButton->setAutoRaise(true);
    m_autoRefreshButton->setToolTip(
        QStringLiteral("每 3 秒把当前页面刷新到最新（网页/手机端写入的数据会自动出现）。\n"
                       "注意：正在编辑的内容（考勤未保存、WPS 改名）不会被覆盖，"
                       "需要时点这里暂停。"));
    connect(m_autoRefreshButton, &QToolButton::toggled, this,
            &MainWindow::setAutoRefreshEnabled);
    statusBar()->addPermanentWidget(m_statusRefresh);
    statusBar()->addPermanentWidget(m_autoRefreshButton);

    m_profileHint = new QLabel(this);
    m_profileHint->setObjectName(QStringLiteral("hint"));
    statusBar()->addPermanentWidget(m_profileHint);
    statusBar()->addPermanentWidget(m_statusDb);

    {
        // 初始化档位：不触发保存，先静音再套用
        const QSignalBlocker blocker(m_profileBox);
        const int index = m_profileBox->findData(settings.profile);
        m_profileBox->setCurrentIndex(index >= 0 ? index : 0);
    }
    // 启动时只更新提示，不套档位默认值——否则上次保存的端口（比如 8089）
    // 每次启动都会被改回 8080，而 8080 经常被别的服务占着。
    applyProfile(currentProfile(), false);

    connect(m_profileBox, &QComboBox::currentIndexChanged, this, [this](int) {
        applyProfile(currentProfile());
        AppSettings settings = AppSettings::load(m_paths);
        settings.profile = currentProfile();
        settings.siteMode = m_controller->siteMode();
        settings.host = m_hostEdit->text().trimmed();
        settings.port = static_cast<quint16>(m_portSpin->value());
        QString error;
        if (!settings.save(m_paths, &error))
            qWarning().noquote() << "保存档位失败：" << error;
        qInfo().noquote() << QStringLiteral("[ui] 运行档位切换为 %1（%2:%3，站点模式 %4）")
                                 .arg(settings.profile, settings.host)
                                 .arg(settings.port)
                                 .arg(settings.siteMode);
    });

    connect(m_startButton, &QPushButton::clicked, this, [this]() {
        // 启动/停止二合一：按当前状态决定动作
        if (m_controller->serviceRunning())
            stopService();
        else
            startService();
    });
    connect(browseButton, &QPushButton::clicked, this, &MainWindow::onOpenBrowser);
    connect(copyButton, &QPushButton::clicked, this, &MainWindow::onCopyAddress);
}

QWidget *MainWindow::buildOverviewPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(12);

    auto *cards = new QHBoxLayout;
    cards->setSpacing(12);
    cards->addWidget(makeStatCard(QStringLiteral("学生人数"), QStringLiteral("在册学生"), &m_statStudents, page));
    cards->addWidget(makeStatCard(QStringLiteral("考勤场次"), QStringLiteral("已记录场次"), &m_statSessions, page));
    cards->addWidget(makeStatCard(QStringLiteral("考勤记录"), QStringLiteral("明细条数"), &m_statRecords, page));
    cards->addWidget(makeStatCard(QStringLiteral("后台用户"), QStringLiteral("可登录账号"), &m_statUsers, page));
    layout->addLayout(cards);

    auto *row = new QHBoxLayout;
    row->setSpacing(12);

    auto *latestBox = new QGroupBox(QStringLiteral("最近一场签到"), page);
    auto *latestLayout = new QVBoxLayout(latestBox);
    m_overviewLatest = new QLabel(QStringLiteral("—"), latestBox);
    m_overviewLatest->setWordWrap(true);
    m_overviewLatest->setTextFormat(Qt::RichText);
    latestLayout->addWidget(m_overviewLatest);
    latestLayout->addStretch(1);
    row->addWidget(latestBox, 1);

    auto *serviceBox = new QGroupBox(QStringLiteral("服务运行状态"), page);
    auto *serviceLayout = new QVBoxLayout(serviceBox);
    m_overviewService = new QLabel(QStringLiteral("—"), serviceBox);
    m_overviewService->setWordWrap(true);
    m_overviewService->setTextFormat(Qt::RichText);
    serviceLayout->addWidget(m_overviewService);
    serviceLayout->addStretch(1);
    row->addWidget(serviceBox, 1);

    layout->addLayout(row);

    auto *quick = new QGroupBox(QStringLiteral("快捷操作"), page);
    auto *quickLayout = new QHBoxLayout(quick);
    quickLayout->setSpacing(8);
    auto *refreshBtn = new QPushButton(QStringLiteral("刷新数据"), quick);
    auto *backupBtn = new QPushButton(QStringLiteral("备份数据库"), quick);
    auto *logBtn = new QPushButton(QStringLiteral("查看日志"), quick);
    auto *webBtn = new QPushButton(QStringLiteral("打开 Web 后台"), quick);
    quickLayout->addWidget(refreshBtn);
    quickLayout->addWidget(backupBtn);
    quickLayout->addWidget(logBtn);
    quickLayout->addWidget(webBtn);
    quickLayout->addStretch(1);
    layout->addWidget(quick);
    layout->addStretch(1);

    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::onRefreshOverview);
    connect(backupBtn, &QPushButton::clicked, this, &MainWindow::onBackup);
    connect(logBtn, &QPushButton::clicked, this, [this]() { m_nav->setCurrentRow(RowLogs); });
    connect(webBtn, &QPushButton::clicked, this, [this]() {
        if (!m_controller->serviceRunning()) {
            notify(this, QStringLiteral("服务未启动"),
                   QStringLiteral("请先点「一键启动服务」，再打开 Web 后台。"));
            return;
        }
        QDesktopServices::openUrl(QUrl(serviceUrl() + QStringLiteral("admin.html")));
    });

    return page;
}

QWidget *MainWindow::buildWpsPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(12);

    // ---- 顶部：公网隧道状态 ----
    auto *tunnelBox = new QGroupBox(QStringLiteral("公网推送通道"), page);
    auto *tunnelLayout = new QHBoxLayout(tunnelBox);
    tunnelLayout->setSpacing(10);

    m_wpsTunnelLabel = new QLabel(QStringLiteral("● 未启动"), tunnelBox);
    m_wpsTunnelLabel->setStyleSheet(QStringLiteral("font-weight:600"));
    m_wpsTunnelLabel->setFixedWidth(220);
    tunnelLayout->addWidget(m_wpsTunnelLabel);

    m_wpsUrl = new QLineEdit(tunnelBox);
    m_wpsUrl->setReadOnly(true);
    m_wpsUrl->setPlaceholderText(QStringLiteral("启动后这里显示公网地址"));
    tunnelLayout->addWidget(m_wpsUrl, 1);

    m_wpsStart = new QPushButton(QStringLiteral("启动通道"), tunnelBox);
    m_wpsStart->setObjectName(QStringLiteral("primary"));
    m_wpsStop = new QPushButton(QStringLiteral("停止"), tunnelBox);
    m_wpsStop->setEnabled(false);
    auto *closeTunnel = new QPushButton(QStringLiteral("管理隧道"), tunnelBox);
    tunnelLayout->addWidget(m_wpsStart);
    tunnelLayout->addWidget(m_wpsStop);
    tunnelLayout->addWidget(closeTunnel);
    layout->addWidget(tunnelBox);

    // ---- 表单列表 ----
    auto *formBox = new QGroupBox(QStringLiteral("已绑定表单（每张表单一个独立令牌）"), page);
    auto *formLayout = new QVBoxLayout(formBox);
    formLayout->setSpacing(8);

    auto *headRow = new QHBoxLayout;
    headRow->addStretch(1);
    auto *addBtn = new QPushButton(QStringLiteral("+ 新建表单"), formBox);
    addBtn->setObjectName(QStringLiteral("primary"));
    headRow->addWidget(addBtn);
    formLayout->addLayout(headRow);

    auto *stagingRow = new QHBoxLayout;
    m_wpsStagingLabel = new QLabel(QStringLiteral("🟢 暂存池为空"), formBox);
    m_wpsStagingLabel->setStyleSheet(QStringLiteral("font-weight:600"));
    stagingRow->addWidget(m_wpsStagingLabel);
    auto *stagingBtn = new QPushButton(QStringLiteral("查看暂存池"), formBox);
    stagingRow->addWidget(stagingBtn);
    stagingRow->addStretch(1);
    formLayout->addLayout(stagingRow);

    m_wpsTable = new QTableWidget(0, 5, formBox);
    m_wpsTable->setHorizontalHeaderLabels(
        {QStringLiteral("状态"), QStringLiteral("名称"), QStringLiteral("待归档"),
         QStringLiteral("定向场次"), QStringLiteral("操作")});
    m_wpsTable->verticalHeader()->setVisible(false);
    m_wpsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_wpsTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_wpsTable->setEditTriggers(QAbstractItemView::DoubleClicked
                                | QAbstractItemView::EditKeyPressed);
    m_wpsTable->horizontalHeader()->setStretchLastSection(true);
    m_wpsTable->setColumnWidth(0, 56);
    m_wpsTable->setColumnWidth(1, 240);
    m_wpsTable->setColumnWidth(2, 70);
    m_wpsTable->setColumnWidth(3, 240);
    m_wpsTable->setColumnWidth(4, 250);
    formLayout->addWidget(m_wpsTable);


    m_wpsInfo = new QLabel(
        QStringLiteral("🟢 Free = 不自动归档，需要手动归档  ·  🟡 已定向 = 空闲 30 分钟后自动归档到该场次"),
        formBox);
    m_wpsInfo->setObjectName(QStringLiteral("hint"));
    m_wpsInfo->setWordWrap(true);
    formLayout->addWidget(m_wpsInfo);
    layout->addWidget(formBox, 1);

    connect(addBtn, &QPushButton::clicked, this, &MainWindow::onAddWpsForm);
    connect(stagingBtn, &QPushButton::clicked, this, &MainWindow::showStagingDialog);
    connect(closeTunnel, &QPushButton::clicked, this, &MainWindow::closeTunnelsDialog);
    connect(m_wpsStart, &QPushButton::clicked, this, [this]() { startTunnel(false); });
    connect(m_wpsStop, &QPushButton::clicked, this, &MainWindow::onStopWpsTunnel);
    connect(m_wpsTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (m_wpsPopulating || !item || item->column() != 1)
            return;
        const QTableWidgetItem *idItem = m_wpsTable->item(item->row(), 0);
        if (!idItem)
            return;
        auto *box = qobject_cast<QComboBox *>(m_wpsTable->cellWidget(item->row(), 3));
        saveWpsFormRow(idItem->data(Qt::UserRole).toLongLong(), item->text().trimmed(),
                       box ? box->currentData().toLongLong() : 0);
    });

    return page;
}

QWidget *MainWindow::buildSettingsPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QHBoxLayout(page);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(12);

    auto *classBox = new QGroupBox(QStringLiteral("班级信息（显示在前台报告与导出文件名中）"), page);
    auto *classLayout = new QVBoxLayout(classBox);
    classLayout->setSpacing(8);

    const auto addField = [&](const QString &label, QLineEdit **target) {
        auto *row = new QHBoxLayout;
        auto *name = new QLabel(label, classBox);
        name->setFixedWidth(88);
        auto *edit = new QLineEdit(classBox);
        *target = edit;
        row->addWidget(name);
        row->addWidget(edit, 1);
        classLayout->addLayout(row);
    };
    addField(QStringLiteral("班级名称"), &m_className);
    addField(QStringLiteral("学期"), &m_classTerm);
    addField(QStringLiteral("默认课程"), &m_classCourse);
    addField(QStringLiteral("接龙说明"), &m_classTimeLabel);
    addField(QStringLiteral("报告访问口令"), &m_accessCode);

    auto *seedRow = new QHBoxLayout;
    auto *seedName = new QLabel(QStringLiteral("新建场次初始状态"), classBox);
    seedName->setFixedWidth(88);
    m_seedStatusBox = new QComboBox(classBox);
    m_seedStatusBox->addItem(QStringLiteral("全部已到（手动点名）"), QStringLiteral("present"));
    m_seedStatusBox->addItem(QStringLiteral("全部未到（按签到回填）"), QStringLiteral("absent"));
    seedRow->addWidget(seedName);
    seedRow->addWidget(m_seedStatusBox, 1);
    classLayout->addLayout(seedRow);

    auto *saveBtn = new QPushButton(QStringLiteral("保存设置"), classBox);
    saveBtn->setObjectName(QStringLiteral("primary"));
    classLayout->addWidget(saveBtn, 0, Qt::AlignLeft);
    classLayout->addStretch(1);
    layout->addWidget(classBox, 1);

    auto *maintBox = new QGroupBox(QStringLiteral("运行与维护"), page);
    auto *maintLayout = new QVBoxLayout(maintBox);
    maintLayout->setSpacing(8);

    auto *backupBtn = new QPushButton(QStringLiteral("备份数据库"), maintBox);
    auto *purgeBtn = new QPushButton(QStringLiteral("清理过期登录凭证"), maintBox);
    auto *openDataBtn = new QPushButton(QStringLiteral("打开数据目录"), maintBox);
    auto *openLogBtn = new QPushButton(QStringLiteral("打开日志目录"), maintBox);
    for (QPushButton *button : {backupBtn, purgeBtn, openDataBtn, openLogBtn})
        maintLayout->addWidget(button);

    // ---- 站点模式：审核期只要个人空间，通过后一键切回完整应用 ----
    auto *modeRow = new QHBoxLayout;
    auto *modeLabel = new QLabel(QStringLiteral("站点模式"), maintBox);
    modeLabel->setFixedWidth(88);
    m_siteModeBox = new QComboBox(maintBox);
    m_siteModeBox->addItem(QStringLiteral("完整应用 · app"), QStringLiteral("app"));
    m_siteModeBox->addItem(QStringLiteral("审核模式 · 只开个人空间"), QStringLiteral("review"));
    m_siteModeBox->setCurrentIndex(AppSettings::load(m_paths).isReviewMode() ? 1 : 0);
    modeRow->addWidget(modeLabel);
    modeRow->addWidget(m_siteModeBox, 1);
    maintLayout->addLayout(modeRow);

    auto *modeHint = new QLabel(
        QStringLiteral("审核模式下只对外提供 /space/ 个人空间页；登录页、后台页、前端脚本"
                       "一律返回 404。切换后需重启服务生效。"), maintBox);
    modeHint->setObjectName(QStringLiteral("hint"));
    modeHint->setWordWrap(true);
    maintLayout->addWidget(modeHint);


    auto *meta = new QLabel(QStringLiteral("数据库：%1\n静态目录：%2\n日志目录：%3")
                                .arg(m_paths.dbPath, m_paths.webRoot, m_paths.logDir),
                            maintBox);
    meta->setObjectName(QStringLiteral("hint"));
    meta->setWordWrap(true);
    meta->setTextInteractionFlags(Qt::TextSelectableByMouse);
    maintLayout->addWidget(meta);
    maintLayout->addStretch(1);
    layout->addWidget(maintBox, 1);


    connect(saveBtn, &QPushButton::clicked, this, &MainWindow::onSaveSettings);
    connect(backupBtn, &QPushButton::clicked, this, &MainWindow::onBackup);
    connect(purgeBtn, &QPushButton::clicked, this, &MainWindow::onPurgeTokens);
    connect(openDataBtn, &QPushButton::clicked, this, [this]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_paths.dataDir));
    });
    connect(openLogBtn, &QPushButton::clicked, this, [this]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_paths.logDir));
    });

    connect(m_siteModeBox, &QComboBox::currentIndexChanged, this, [this](int) {
        AppSettings settings = AppSettings::load(m_paths);
        settings.siteMode = m_siteModeBox->currentData().toString();
        QString error;
        if (!settings.save(m_paths, &error)) {
            notify(this, QStringLiteral("保存失败"),
                   QStringLiteral("配置文件写入失败：%1").arg(error));
            return;
        }
        m_controller->setSiteMode(settings.siteMode);
        qInfo().noquote() << QStringLiteral("[ui] 站点模式切换为 %1").arg(settings.siteMode);
        notify(this, QStringLiteral("站点模式已切换"),
               QStringLiteral("当前：%1\n\n重启服务后生效。")
                   .arg(m_siteModeBox->currentText()));
    });

    return page;
}

void MainWindow::wireController()
{
    connect(m_controller, &ServiceController::serviceStateChanged, this,
            &MainWindow::onServiceStateChanged);
    connect(m_controller, &ServiceController::databaseStateChanged, this, [this](bool) {
        refreshAllPages();
    });
    connect(m_sessionsPage, &SessionsPage::attendanceRequested, this,
            &MainWindow::onOpenAttendance);
}

void MainWindow::refreshAllPages()
{
    Repository *repository = m_controller->repository();
    if (m_databasePage)
        m_databasePage->setRepository(repository);
    if (m_studentsPage)
        m_studentsPage->setRepository(repository);
    if (m_sessionsPage)
        m_sessionsPage->setRepository(repository);
    if (m_attendancePage)
        m_attendancePage->setRepository(repository);
    if (m_usersPage)
        m_usersPage->setRepository(repository);

    if (repository)
        refreshWpsForms();
    reloadSettingsFields();
    onRefreshOverview();
}

void MainWindow::reloadSettingsFields()
{
    Repository *repository = m_controller ? m_controller->repository() : nullptr;
    if (!repository)
        return;
    if (m_className)
        m_className->setText(repository->setting(QStringLiteral("class.name")));
    if (m_classTerm)
        m_classTerm->setText(repository->setting(QStringLiteral("class.term")));
    if (m_classCourse)
        m_classCourse->setText(repository->setting(QStringLiteral("class.course")));
    if (m_classTimeLabel)
        m_classTimeLabel->setText(repository->setting(QStringLiteral("class.timeLabel")));
    if (m_accessCode)
        m_accessCode->setText(repository->setting(QStringLiteral("site.accessCode")));
    if (m_seedStatusBox) {
        const QString seed = repository->setting(QStringLiteral("session.defaultStatus"),
                                                 QStringLiteral("present"));
        m_seedStatusBox->setCurrentIndex(seed == QLatin1String("absent") ? 1 : 0);
    }
}

void MainWindow::refreshCurrentPage()
{
    const int row = m_nav ? m_nav->currentRow() : RowOverview;
    switch (row) {
    case RowOverview:
        onRefreshOverview();
        break;
    case RowSessions:
        if (m_sessionsPage)
            m_sessionsPage->refreshLive();
        break;
    case RowAttendance:
        if (m_attendancePage)
            m_attendancePage->refreshLive();
        break;
    case RowWps:
        refreshWpsFormsLive();
        break;
    case RowStudents:
        if (m_studentsPage)
            m_studentsPage->refreshLive();
        break;
    case RowUsers:
        if (m_usersPage)
            m_usersPage->refreshLive();
        break;
    case RowDatabase:
        if (m_databasePage)
            m_databasePage->refreshLive();
        break;
    default:
        // 日志页由 LogHub 实时推送；设置页是本地表单，不自动覆盖用户输入
        break;
    }
}

void MainWindow::onAutoRefreshTick()
{
    if (!m_autoRefreshEnabled || !m_controller || !m_controller->databaseOpen())
        return;

    // 有模态框（确认框 / 暂存池 / 流入考勤）时先不动页面：避免抢焦点、重排列表
    if (QApplication::activeModalWidget())
        return;

    refreshCurrentPage();
    // 暂存池数量与当前页无关，始终更新：WPS 推送是最需要"立刻看见"的事件
    updateWpsPoolLabel();
    if (m_statusRefresh) {
        m_statusRefresh->setText(QStringLiteral("已更新 %1")
                                     .arg(QTime::currentTime().toString(
                                         QStringLiteral("HH:mm:ss"))));
    }
}

void MainWindow::setAutoRefreshEnabled(bool enabled)
{
    m_autoRefreshEnabled = enabled;
    if (m_autoRefresh) {
        if (enabled)
            m_autoRefresh->start();
        else
            m_autoRefresh->stop();
    }
    if (m_autoRefreshButton && m_autoRefreshButton->isChecked() != enabled) {
        const QSignalBlocker blocker(m_autoRefreshButton);
        m_autoRefreshButton->setChecked(enabled);
    }
    if (m_statusRefresh) {
        m_statusRefresh->setText(enabled ? QStringLiteral("自动刷新 · 3 秒")
                                         : QStringLiteral("自动刷新已关闭"));
    }
    if (enabled)
        refreshCurrentPage();
}

void MainWindow::updateWpsPoolLabel()
{
    Repository *repository = m_controller ? m_controller->repository() : nullptr;
    if (!repository || !m_wpsStagingLabel)
        return;
    QString error;
    const int pendingAll = repository->countStagingPending(0, &error);
    m_wpsStagingLabel->setText(pendingAll > 0
        ? QStringLiteral("🟡 暂存池 %1 条待处理").arg(pendingAll)
        : QStringLiteral("🟢 暂存池为空"));
    m_wpsStagingLabel->setStyleSheet(
        pendingAll > 0 ? QStringLiteral("color:#8a5a12;font-weight:600")
                       : QStringLiteral("color:#1f7a6e;font-weight:600"));
}

void MainWindow::refreshWpsFormsLive()
{
    Repository *repository = m_controller ? m_controller->repository() : nullptr;
    if (!repository || !m_wpsTable)
        return;

    QString error;
    QVector<WpsFormRow> forms;
    if (!repository->listWpsForms(&forms, &error))
        return;
    QVector<SessionRow> sessions;
    int total = 0;
    repository->listSessions(200, 0, &sessions, &total, &error);

    // 结构签名与上次整表刷新时不一致（表单增删、改名、改定向、场次增删）
    // 就整表重建——否则「定向场次」下拉永远停在旧列表，新建的场次选不到。
    QStringList sig;
    for (const WpsFormRow &form : forms) {
        sig << QStringLiteral("f%1|%2|%3")
                   .arg(form.id).arg(form.name).arg(form.targetSessionId);
    }
    for (const SessionRow &session : sessions)
        sig << QStringLiteral("s%1|%2|%3").arg(session.id).arg(session.date, session.course);
    const bool structureChanged = sig.join(QChar(0x1f)) != m_wpsStructureSig;
    if (structureChanged) {
        // 用户正在这一屏改名、或正拉着下拉：先不动，等他点走下一秒再重建
        if (focusInside(m_wpsTable) || QApplication::activePopupWidget())
            return;
        refreshWpsForms();
        return;
    }

    // 结构没变：只把「待归档」数字就地改掉，不重建控件、不打断改名与定向下拉
    for (int i = 0; i < m_wpsTable->rowCount(); ++i) {
        QTableWidgetItem *idItem = m_wpsTable->item(i, 0);
        QTableWidgetItem *pendingItem = m_wpsTable->item(i, 2);
        if (!idItem || !pendingItem)
            continue;
        const qint64 id = idItem->data(Qt::UserRole).toLongLong();
        const QString text = QString::number(repository->countStagingPending(id, &error));
        if (pendingItem->text() != text)
            pendingItem->setText(text);
    }
    updateWpsPoolLabel();
}

QString MainWindow::serviceUrl() const
{
    if (m_controller->serviceRunning())
        return localAddress(m_controller->servicePort());
    return localAddress(static_cast<quint16>(m_portSpin->value()));
}



QVector<QPair<QString, QString>> MainWindow::queryTunnels()
{
    // cpolar 本地管理接口（ngrok 风格）：返回 {tunnels:[{public_url, proto, config:{addr}, name}]}
    QVector<QPair<QString, QString>> result;
    QNetworkAccessManager manager;
    QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:4042/api/tunnels")));
    request.setTransferTimeout(2500);
    QNetworkReply *reply = manager.get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    const QByteArray body = reply->readAll();
    reply->deleteLater();
    if (body.isEmpty())
        return result;
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    for (const QJsonValue &value : root.value(QStringLiteral("tunnels")).toArray()) {
        const QJsonObject tunnel = value.toObject();
        const QString url = tunnel.value(QStringLiteral("public_url")).toString();
        QString addr = tunnel.value(QStringLiteral("config")).toObject()
                           .value(QStringLiteral("addr")).toString();
        if (addr.isEmpty())
            addr = tunnel.value(QStringLiteral("addr")).toString();
        if (!url.isEmpty())
            result.append({url, addr});
    }
    return result;
}

void MainWindow::closeTunnelsDialog()
{
    const auto tunnels = queryTunnels();
    if (tunnels.isEmpty()) {
        notify(this, QStringLiteral("没有正在运行的隧道"), QStringLiteral("当前没有需要关闭的隧道"));
        return;
    }
    QStringList labels;
    for (const auto &item : tunnels)
        labels << QStringLiteral("%1  →  本地 %2").arg(item.first, item.second);
    bool ok = false;
    const QString chosen = QInputDialog::getItem(
        this, QStringLiteral("关闭隧道"),
        QStringLiteral("选择要关闭的隧道（关闭后该地址立即失效）："), labels, 0, false, &ok);
    if (!ok || chosen.isEmpty())
        return;

    // cpolar 管理接口不支持逐条删除时，退化为结束全部 cpolar 进程
    QProcess killer;
    killer.start(QStringLiteral("taskkill"),
                 {QStringLiteral("/F"), QStringLiteral("/IM"), QStringLiteral("cpolar.exe"),
                  QStringLiteral("/T")});
    killer.waitForFinished(4000);
    m_wpsBase.clear();
    if (m_tunnel && m_tunnel->state() != QProcess::NotRunning)
        m_tunnel->kill();
    refreshWpsForms();
    notify(this, QStringLiteral("隧道已关闭"),
           QStringLiteral("已结束 cpolar 进程；重新点「启动通道」会新建一条"));
}

void MainWindow::startTunnel(bool forNewForm)
{
    if (m_wpsPendingCreate || (m_tunnel && m_tunnel->state() != QProcess::NotRunning)) {
        notify(this, QStringLiteral("通道正在启动"),
               QStringLiteral("等状态变成「● 已就绪」，URL 会自动填好"));
        return;
    }
    Repository *repository = m_controller->repository();
    if (!repository)
        return;

    // 先看本机有没有已经在跑的隧道：有就直接用，不重复起进程
    const auto existing = queryTunnels();
    if (!existing.isEmpty()) {
        QString picked = existing.first().first;
        if (existing.size() > 1) {
            QStringList labels;
            for (const auto &item : existing)
                labels << QStringLiteral("%1  →  本地 %2").arg(item.first, item.second);
            bool ok = false;
            const QString chosen = QInputDialog::getItem(
                this, QStringLiteral("已有隧道"),
                QStringLiteral("检测到多条隧道，选择要使用的一条："), labels, 0, false, &ok);
            if (!ok || chosen.isEmpty())
                return;
            picked = chosen.section(QStringLiteral("  →"), 0, 0).trimmed();
        }
        m_wpsBase = picked;
        if (m_wpsTunnelLabel) {
            m_wpsTunnelLabel->setText(QStringLiteral("● 已就绪"));
            m_wpsTunnelLabel->setStyleSheet(QStringLiteral("color:#1f7a6e;font-weight:600"));
        }
        if (m_wpsUrl)
            m_wpsUrl->setText(m_wpsBase);
        if (m_wpsStart)
            m_wpsStart->setEnabled(false);
        if (m_wpsStop)
            m_wpsStop->setEnabled(true);
        {
            QString saveError;
            repository->setSetting(QStringLiteral("wps.publicBase"), m_wpsBase, &saveError);
        }
        if (m_wpsPendingCreate) {
            m_wpsPendingCreate = false;
            onAddWpsForm();
        } else {
            notify(this, QStringLiteral("已复用现有隧道"),
                   QStringLiteral("地址：\n%1\n\n无需重新启动，直接用它即可").arg(m_wpsBase));
        }
        return;
    }

    m_wpsToken = repository->setting(QStringLiteral("wps.webhookToken"));
    if (m_wpsToken.isEmpty()) {
        QByteArray raw(24, 0);
        for (int i = 0; i < raw.size(); ++i)
            raw[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
        m_wpsToken = QString::fromLatin1(raw.toHex());
        QString saveError;
        repository->setSetting(QStringLiteral("wps.webhookToken"), m_wpsToken, &saveError);
    }

    QString cpolar = QStringLiteral("D:/AAA_Software/Cpolar/cpolar.exe");
    if (!QFileInfo::exists(cpolar)) {
        cpolar = QStandardPaths::findExecutable(QStringLiteral("cpolar"));
        if (cpolar.isEmpty()) {
            notify(this, QStringLiteral("找不到 cpolar"),
                   QStringLiteral("请把 cpolar.exe 放到 D:\\AAA_Software\\Cpolar\\ 或加入 PATH"));
            return;
        }
    }

    int targetPort = 80;
    if (!m_controller->serviceRunning()) {
        QTcpSocket probe;
        probe.connectToHost(QStringLiteral("127.0.0.1"), 80);
        if (!probe.waitForConnected(300))
            targetPort = m_portSpin->value();
    } else {
        targetPort = m_controller->servicePort();
    }

    m_wpsPendingCreate = forNewForm;
    m_tunnel = new QProcess(this);
    m_tunnel->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_tunnel, &QProcess::readyRead, this, [this, repository]() {
        const QString text = QString::fromUtf8(m_tunnel->readAll());
        const QRegularExpression re(
            QStringLiteral("https://[a-z0-9-]+(?:\\.r\\d+)?\\.(?:vip\\.)?cpolar\\.(?:top|cn|io|com)"));
        const QRegularExpressionMatch match = re.match(text);
        if (!match.hasMatch())
            return;
        m_wpsBase = match.captured(0);
        if (m_wpsTunnelLabel) {
            m_wpsTunnelLabel->setText(QStringLiteral("● 已就绪"));
            m_wpsTunnelLabel->setStyleSheet(QStringLiteral("color:#1f7a6e;font-weight:600"));
        }
        if (m_wpsUrl)
            m_wpsUrl->setText(m_wpsBase);
        if (m_wpsStop)
            m_wpsStop->setEnabled(true);
        if (m_wpsStart)
            m_wpsStart->setEnabled(false);
        QString saveError;
        repository->setSetting(QStringLiteral("wps.publicBase"), m_wpsBase, &saveError);
        if (m_wpsPendingCreate) {
            m_wpsPendingCreate = false;
            onAddWpsForm();
        }
    });
    connect(m_tunnel, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        Q_UNUSED(error);
        notify(this, QStringLiteral("通道启动失败"),
               QStringLiteral("%1\n\n请确认 cpolar 已安装且未被其他实例占用。")
                   .arg(m_tunnel ? m_tunnel->errorString() : QString()));
        if (m_wpsTunnelLabel) {
            m_wpsTunnelLabel->setText(QStringLiteral("● 启动失败"));
            m_wpsTunnelLabel->setStyleSheet(QStringLiteral("color:#b8402a;font-weight:600"));
        }
        if (m_wpsStart)
            m_wpsStart->setEnabled(true);
    });
    connect(m_tunnel, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int, QProcess::ExitStatus) {
        if (m_wpsTunnelLabel) {
            m_wpsTunnelLabel->setText(QStringLiteral("● 未启动"));
            m_wpsTunnelLabel->setStyleSheet(QString());
        }
        const bool neverReady = m_wpsBase.isEmpty();
        m_wpsBase.clear();
        m_wpsPendingCreate = false;
        if (m_wpsStart)
            m_wpsStart->setEnabled(true);
        if (m_wpsStop)
            m_wpsStop->setEnabled(false);
        if (neverReady) {
            const QString tail = m_tunnel ? m_tunnel->readAllStandardOutput() : QByteArray();
            QString hint = QStringLiteral("cpolar 已退出，但没拿到公网地址。");
            if (!tail.trimmed().isEmpty())
                hint += QStringLiteral("\n\n输出：\n") + tail.right(400);
            else
                hint += QStringLiteral("\n\n常见原因：机器上已有 cpolar 实例在跑，先全部结束再试。");
            notify(this, QStringLiteral("通道未就绪"), hint);
        }
    });

    if (m_wpsTunnelLabel) {
        m_wpsTunnelLabel->setText(QStringLiteral("● 启动中…"));
        m_wpsTunnelLabel->setStyleSheet(QStringLiteral("color:#8a5a12;font-weight:600"));
    }
    if (m_wpsStart)
        m_wpsStart->setEnabled(false);
    m_tunnel->start(cpolar, {QStringLiteral("http"), QString::number(targetPort),
                             QStringLiteral("-log=stdout")});
}

void MainWindow::onStopWpsTunnel()
{
    if (!m_tunnel || m_tunnel->state() == QProcess::NotRunning)
        return;
    m_tunnel->kill();
    m_tunnel->waitForFinished(3000);
    m_wpsBase.clear();
    if (m_wpsTunnelLabel) {
        m_wpsTunnelLabel->setText(QStringLiteral("● 未启动"));
        m_wpsTunnelLabel->setStyleSheet(QString());
    }
    if (m_wpsStart)
        m_wpsStart->setEnabled(true);
    if (m_wpsStop)
        m_wpsStop->setEnabled(false);
}

void MainWindow::onCopyWpsUrl()
{
    if (m_wpsUrl)
        QGuiApplication::clipboard()->setText(m_wpsUrl->text().trimmed());
}

void MainWindow::refreshWpsForms()
{
    Repository *repository = m_controller->repository();
    if (!repository || !m_wpsTable)
        return;

    QVector<WpsFormRow> forms;
    QString error;
    repository->listWpsForms(&forms, &error);

    QVector<SessionRow> sessions;
    int total = 0;
    repository->listSessions(200, 0, &sessions, &total, &error);

    m_wpsPopulating = true;
    m_wpsTable->setRowCount(forms.size());
    for (int i = 0; i < forms.size(); ++i) {
        const WpsFormRow form = forms.at(i);

        // 状态灯
        auto *stateItem = new QTableWidgetItem(form.targetSessionId > 0 ? QStringLiteral("🟡")
                                                                        : QStringLiteral("🟢"));
        stateItem->setFlags(stateItem->flags() & ~Qt::ItemIsEditable);
        stateItem->setData(Qt::UserRole, QVariant(qlonglong(form.id)));
        stateItem->setToolTip(form.targetSessionId > 0 ? QStringLiteral("已定向：空闲后自动归档")
                                                       : QStringLiteral("Free：不自动归档"));
        m_wpsTable->setItem(i, 0, stateItem);

        // 名称（双击可改，改完自动保存）
        auto *nameItem = new QTableWidgetItem(form.name);
        m_wpsTable->setItem(i, 1, nameItem);

        // 待归档
        auto *pendingItem = new QTableWidgetItem(
            QString::number(repository->countStagingPending(form.id, &error)));
        pendingItem->setFlags(pendingItem->flags() & ~Qt::ItemIsEditable);
        pendingItem->setTextAlignment(Qt::AlignCenter);
        m_wpsTable->setItem(i, 2, pendingItem);

        // 定向场次（改了立刻生效）
        auto *targetBox = new QComboBox(m_wpsTable);
        targetBox->addItem(QStringLiteral("Free（不自动归档）"), QVariant(qlonglong(0)));
        for (const SessionRow &session : sessions)
            targetBox->addItem(QStringLiteral("%1 · %2").arg(session.date, session.course),
                               QVariant(qlonglong(session.id)));
        const int index = targetBox->findData(QVariant(qlonglong(form.targetSessionId)));
        targetBox->setCurrentIndex(index >= 0 ? index : 0);
        m_wpsTable->setCellWidget(i, 3, targetBox);

        // 行内操作
        auto *ops = new QWidget(m_wpsTable);
        auto *opsLayout = new QHBoxLayout(ops);
        opsLayout->setContentsMargins(2, 2, 2, 2);
        opsLayout->setSpacing(4);
        const auto makeButton = [ops](const QString &text) {
            auto *button = new QPushButton(text, ops);
            button->setFlat(false);
            button->setFixedHeight(26);
            return button;
        };
        auto *copyBtn = makeButton(QStringLiteral("地址"));
        auto *clearBtn = makeButton(QStringLiteral("解除"));
        auto *deleteBtn = makeButton(QStringLiteral("删除"));
        opsLayout->addWidget(copyBtn);
        opsLayout->addWidget(clearBtn);
        opsLayout->addWidget(deleteBtn);
        opsLayout->addStretch(1);
        m_wpsTable->setCellWidget(i, 4, ops);

        connect(copyBtn, &QPushButton::clicked, this, [this, form]() { copyWpsPath(form.id); });
        connect(clearBtn, &QPushButton::clicked, this, [this, form]() { clearWpsTarget(form.id); });
        connect(deleteBtn, &QPushButton::clicked, this, [this, form]() { deleteWpsFormRow(form.id); });
        connect(targetBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this, i, targetBox]() {
            if (m_wpsPopulating)
                return;
            const QTableWidgetItem *idItem = m_wpsTable->item(i, 0);
            const QTableWidgetItem *nameItem = m_wpsTable->item(i, 1);
            if (!idItem || !nameItem)
                return;
            const qint64 formId = idItem->data(Qt::UserRole).toLongLong();
            const qint64 target = targetBox->currentData().toLongLong();
            Repository *repository = m_controller->repository();
            QString dbError;
            const int pending = repository->countStagingPending(formId, &dbError);
            if (target > 0 && pending > 0) {
                const auto answer = QMessageBox::question(
                    this, QStringLiteral("暂存池还有记录"),
                    QStringLiteral("暂存池里有 %1 条该表单的记录。\n\n"
                                   "「Yes」= 一起输出到该场次并完成定向\n"
                                   "「No」= 停止定向（暂存池保留，可逐条删除）")
                        .arg(pending),
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
                if (answer != QMessageBox::Yes) {
                    refreshWpsForms();  // 还原下拉
                    statusBar()->showMessage(QStringLiteral("已取消定向，暂存池保留"), 3000);
                    return;
                }
                repository->updateWpsForm(formId, nameItem->text().trimmed(), target, &dbError);
                refreshWpsForms();
                notify(this, QStringLiteral("已定向"),
                       QStringLiteral("暂存池里的 %1 条记录会在 1 分钟内自动输出到该场次")
                           .arg(pending));
                return;
            }
            saveWpsFormRow(formId, nameItem->text().trimmed(), target);
        });
    }
    m_wpsPopulating = false;
    m_wpsTable->resizeRowsToContents();

    // 记下结构签名（表单 id/名称/定向 + 场次列表）：
    // 自动刷新拿它比对，决定要不要重建整表（下拉里的场次可能被别人新建/删掉）
    QStringList sig;
    for (const WpsFormRow &form : forms) {
        sig << QStringLiteral("f%1|%2|%3")
                   .arg(form.id).arg(form.name).arg(form.targetSessionId);
    }
    for (const SessionRow &session : sessions)
        sig << QStringLiteral("s%1|%2|%3").arg(session.id).arg(session.date, session.course);
    m_wpsStructureSig = sig.join(QChar(0x1f));

    updateWpsPoolLabel();
    if (m_wpsTunnelLabel) {
        const bool ready = !m_wpsBase.isEmpty();
        m_wpsTunnelLabel->setText(ready ? QStringLiteral("● 已就绪") : QStringLiteral("● 未启动"));
        m_wpsTunnelLabel->setStyleSheet(ready ? QStringLiteral("color:#1f7a6e;font-weight:600")
                                              : QString());
    }
    if (m_wpsUrl && !m_wpsBase.isEmpty())
        m_wpsUrl->setText(m_wpsBase);
    m_wpsInfo->setText(
        forms.isEmpty()
            ? QStringLiteral("还没有表单，点右上角「+ 新建表单」：通道会自动启动，地址会自动复制")
            : QStringLiteral("共 %1 张表单 · 🟢 Free 不自动归档 / 🟡 已定向空闲后自动归档 · "
                             "双击名称可改名，改完自动保存")
                  .arg(forms.size()));
}

void MainWindow::saveWpsFormRow(qint64 id, const QString &name, qint64 targetSessionId)
{
    Repository *repository = m_controller->repository();
    if (!repository || id <= 0)
        return;
    QString error;
    if (!repository->updateWpsForm(id, name, targetSessionId, &error)) {
        notify(this, QStringLiteral("保存失败"), error);
        return;
    }
    refreshWpsForms();
    statusBar()->showMessage(QStringLiteral("已保存"), 2000);
}

void MainWindow::onAdmitStaging(const StagingRow &row)
{
    Repository *repository = m_controller->repository();
    if (!repository)
        return;

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("流入考勤"));
    auto *outer = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;

    auto *personEdit = new QLineEdit(&dialog);
    // 预填：能识别就用学号，否则用原始打卡人信息，审核员可改
    personEdit->setText(row.studentNo.isEmpty() ? row.person : row.studentNo);
    form->addRow(QStringLiteral("签到人信息"), personEdit);

    auto *statusBox = new QComboBox(&dialog);
    const QVector<QPair<QString, QString>> statuses = {
        {QStringLiteral("已到"), QStringLiteral("present")},
        {QStringLiteral("请假"), QStringLiteral("leave")},
        {QStringLiteral("特殊情况"), QStringLiteral("special")},
        {QStringLiteral("缺勤"), QStringLiteral("absent")},
    };
    for (const auto &item : statuses)
        statusBox->addItem(item.first, item.second);
    const int statusIndex = statusBox->findData(row.status);
    statusBox->setCurrentIndex(statusIndex >= 0 ? statusIndex : 0);
    form->addRow(QStringLiteral("状态"), statusBox);

    auto *noteEdit = new QLineEdit(&dialog);
    noteEdit->setText(row.note);
    form->addRow(QStringLiteral("备注"), noteEdit);

    auto *sessionBox = new QComboBox(&dialog);
    QVector<SessionRow> sessions;
    int sessionTotal = 0;
    QString dbError;
    repository->listSessions(200, 0, &sessions, &sessionTotal, &dbError);
    for (const SessionRow &session : sessions)
        sessionBox->addItem(QStringLiteral("%1 · %2").arg(session.date, session.course),
                            QVariant(qlonglong(session.id)));
    qint64 defaultSession = 0;
    if (row.formId > 0) {
        WpsFormRow formRow;
        if (repository->wpsFormById(row.formId, &formRow, &dbError))
            defaultSession = formRow.targetSessionId;
    }
    const int sessionIndex = sessionBox->findData(QVariant(qlonglong(defaultSession)));
    if (sessionIndex >= 0)
        sessionBox->setCurrentIndex(sessionIndex);
    form->addRow(QStringLiteral("流入场次"), sessionBox);

    outer->addLayout(form);
    auto *buttons = new QHBoxLayout;
    auto *cancel = new QPushButton(QStringLiteral("取消"), &dialog);
    auto *ok = new QPushButton(QStringLiteral("确认流入"), &dialog);
    ok->setObjectName(QStringLiteral("primary"));
    buttons->addStretch(1);
    buttons->addWidget(cancel);
    buttons->addWidget(ok);
    outer->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);

    if (dialog.exec() != QDialog::Accepted)
        return;

    const QString person = personEdit->text().trimmed();
    const QString status = statusBox->currentData().toString();
    const QString note = noteEdit->text().trimmed();
    const qint64 sessionId = sessionBox->currentData().toLongLong();
    if (person.isEmpty() || sessionId <= 0) {
        notify(this, QStringLiteral("信息不完整"), QStringLiteral("签到人信息和场次都要填"));
        return;
    }

    // 解析学号（纯数字当学号，否则按姓名匹配）
    QString studentNo = person;
    static const QRegularExpression digits(QStringLiteral("^[0-9]{6,}$"));
    StudentRow student;
    QString error;
    if (!digits.match(person).hasMatch()) {
        QVector<StudentRow> students;
        repository->listStudents(QString(), &students, &error);
        QString matched;
        int hits = 0;
        for (const StudentRow &candidate : students) {
            if (candidate.name.trimmed() == person.simplified()) {
                ++hits;
                matched = candidate.studentNo;
            }
        }
        if (hits == 0) {
            notify(this, QStringLiteral("名单里没有"), person);
            return;
        }
        if (hits > 1) {
            notify(this, QStringLiteral("重名"), QStringLiteral("请改填学号"));
            return;
        }
        studentNo = matched;
    }
    if (!repository->studentByNo(studentNo, &student, &error)) {
        notify(this, QStringLiteral("学号不在名单"), studentNo);
        return;
    }

    IntegrationService integrations(*repository);
    CheckinService checkin(*repository, integrations);

    checkin::Request request;
    request.channel = checkin::Channel::Wps;
    request.sessionId = sessionId;
    request.studentNo = student.studentNo;
    request.status = status;
    request.note = note;   // 「流入考勤」里填的备注要真的写进考勤明细
    request.force = true;
    request.idempotencyKey =
        QStringLiteral("wps-admit-%1-%2").arg(sessionId).arg(student.studentNo);
    QJsonObject evidence;
    evidence.insert(QStringLiteral("source"), QStringLiteral("staging-admit-console"));
    evidence.insert(QStringLiteral("stagedId"), row.id);
    evidence.insert(QStringLiteral("rawPerson"), row.person);
    if (!note.isEmpty())
        evidence.insert(QStringLiteral("note"), note);
    request.evidence = evidence;

    const checkin::Result result =
        checkin.submit(request, QStringLiteral("console"), QStringLiteral("local"));
    if (result.outcome == checkin::Outcome::Rejected) {
        notify(this, QStringLiteral("流入失败"), result.message);
        return;
    }
    QVector<qint64> ids{row.id};
    repository->markStagingArchived(ids, sessionId, &error);
    notify(this, QStringLiteral("已流入考勤"),
           QStringLiteral("%1 · %2").arg(student.name, statusBox->currentText()));
    refreshWpsForms();
}

void MainWindow::showStagingDialog()
{
    Repository *repository = m_controller->repository();
    if (!repository)
        return;

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("暂存池"));
    dialog.resize(640, 430);
    auto *layout = new QVBoxLayout(&dialog);

    // 与 StagingService::staleTtlMinutes() 同一个设置项，别再写死数字
    int staleTtl = repository->setting(QStringLiteral("wps.stagingTtlMinutes")).toInt();
    if (staleTtl <= 0)
        staleTtl = 15;
    auto *hint = new QLabel(
        QStringLiteral("Free（未定向）表单的暂存记录 %1 分钟后自动清理；"
                       "已定向表单的打卡会实时入库。")
            .arg(staleTtl),
        &dialog);
    hint->setObjectName(QStringLiteral("hint"));
    hint->setWordWrap(true);
    layout->addWidget(hint);

    // 按表单筛选，避免多张表单的暂存混在一起
    auto *filterRow = new QHBoxLayout;
    filterRow->addWidget(new QLabel(QStringLiteral("表单"), &dialog));
    auto *formFilter = new QComboBox(&dialog);
    QVector<WpsFormRow> forms;
    QString formError;
    repository->listWpsForms(&forms, &formError);
    formFilter->addItem(QStringLiteral("全部表单"), QVariant(qlonglong(0)));
    for (const WpsFormRow &form : forms)
        formFilter->addItem(form.name.isEmpty() ? QStringLiteral("表单 #%1").arg(form.id) : form.name,
                            QVariant(qlonglong(form.id)));
    filterRow->addWidget(formFilter, 1);
    layout->addLayout(filterRow);

    auto *table = new QTableWidget(0, 4, &dialog);
    table->setHorizontalHeaderLabels({QStringLiteral("时间"), QStringLiteral("打卡人"),
                                      QStringLiteral("状态"), QStringLiteral("操作")});
    table->verticalHeader()->setVisible(false);
    table->setColumnWidth(0, 130);
    table->setColumnWidth(1, 220);
    table->setColumnWidth(2, 80);
    table->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(table, 1);

    auto reload = std::make_shared<std::function<void()>>();
    *reload = [this, repository, table, reload, formFilter, &dialog]() {
        const qint64 formId = formFilter->currentData().toLongLong();
        QVector<StagingRow> rows;
        QString error;
        repository->listStaging(300, true, &rows, &error);
        QVector<StagingRow> filtered;
        for (const StagingRow &row : rows) {
            if (formId <= 0 || row.formId == formId)
                filtered.append(row);
        }
        // 自动刷新反复进来：记住滚动位置，别每 3 秒把人弹回顶部
        QScrollBar *bar = table->verticalScrollBar();
        const int scroll = bar->value();
        table->setRowCount(filtered.size());
        for (int i = 0; i < filtered.size(); ++i) {
            const StagingRow row = filtered.at(i);
            QString when = row.pushedAt;
            when.replace(QLatin1Char('T'), QLatin1Char(' '));
            table->setItem(i, 0, new QTableWidgetItem(when.mid(5, 16)));
            table->setItem(i, 1, new QTableWidgetItem(
                row.studentName.isEmpty() ? row.person : row.studentName));
            table->setItem(i, 2, new QTableWidgetItem(row.status));
            auto *ops = new QWidget(table);
            auto *opsLayout = new QHBoxLayout(ops);
            opsLayout->setContentsMargins(2, 2, 2, 2);
            auto *admit = new QPushButton(QStringLiteral("流入考勤"), ops);
            admit->setFixedHeight(24);
            auto *del = new QPushButton(QStringLiteral("删除"), ops);
            del->setFixedHeight(24);
            opsLayout->addWidget(admit);
            opsLayout->addWidget(del);
            opsLayout->addStretch(1);
            table->setCellWidget(i, 3, ops);
            const qint64 id = row.id;
            QObject::connect(del, &QPushButton::clicked, table,
                             [repository, reload, id]() {
                                 QString err;
                                 repository->deleteStaging(id, &err);
                                 (*reload)();
                             });
            QObject::connect(admit, &QPushButton::clicked, &dialog, [this, repository, row, reload]() {
                onAdmitStaging(row);
                (*reload)();
            });
        }
        bar->setValue(scroll);
    };

    auto *buttons = new QHBoxLayout;
    auto *autoRefreshBox = new QCheckBox(QStringLiteral("自动刷新（3 秒）"), &dialog);
    autoRefreshBox->setChecked(true);
    autoRefreshBox->setToolTip(QStringLiteral("WPS 推送随时会进来，取消勾选可暂停重排"));
    auto *clearAll = new QPushButton(QStringLiteral("全部删除"), &dialog);
    auto *refresh = new QPushButton(QStringLiteral("刷新"), &dialog);
    auto *close = new QPushButton(QStringLiteral("关闭"), &dialog);
    buttons->addWidget(autoRefreshBox);
    buttons->addWidget(clearAll);
    buttons->addWidget(refresh);
    buttons->addStretch(1);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    // 暂存池是"实时看板"：开着就每 3 秒自己刷新，不用手点「刷新」
    auto *stagingTimer = new QTimer(&dialog);
    stagingTimer->setInterval(3000);
    QObject::connect(stagingTimer, &QTimer::timeout, &dialog, [reload, &dialog]() {
        // 「流入考勤」等子对话框打开时不重排列表，避免点到刚刷新的另一行
        if (QApplication::activeModalWidget() != &dialog)
            return;
        (*reload)();
    });
    QObject::connect(autoRefreshBox, &QCheckBox::toggled, &dialog,
                     [stagingTimer](bool on) {
                         if (on)
                             stagingTimer->start();
                         else
                             stagingTimer->stop();
                     });
    stagingTimer->start();

    QObject::connect(clearAll, &QPushButton::clicked, &dialog,
                     [repository, reload, &dialog]() {
                         if (QMessageBox::question(&dialog, QStringLiteral("全部删除"),
                                                   QStringLiteral("清空暂存池内全部待处理记录？"))
                             != QMessageBox::Yes)
                             return;
                         QString err;
                         repository->clearStagingPending(0, &err);
                         (*reload)();
                     });
    QObject::connect(refresh, &QPushButton::clicked, &dialog, [reload]() { (*reload)(); });
    QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);

    QObject::connect(formFilter, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog,
                     [reload]() { (*reload)(); });
    (*reload)();
    dialog.exec();
    refreshWpsForms();
}

void MainWindow::clearWpsTarget(qint64 id)
{
    Repository *repository = m_controller->repository();
    if (!repository)
        return;
    WpsFormRow form;
    QString error;
    if (!repository->wpsFormById(id, &form, &error)
        || !repository->updateWpsForm(id, form.name, 0, &error)) {
        notify(this, QStringLiteral("解除失败"), error);
        return;
    }
    refreshWpsForms();
    statusBar()->showMessage(QStringLiteral("已解除定向（Free）"), 2000);
}

void MainWindow::copyWpsPath(qint64 id)
{
    Repository *repository = m_controller->repository();
    if (!repository)
        return;
    WpsFormRow form;
    QString error;
    if (!repository->wpsFormById(id, &form, &error))
        return;
    const QString path = QStringLiteral("/api/integrations/wps/webhook/") + form.token
        + QStringLiteral("?bind_code=");
    const QString full = m_wpsBase.isEmpty() ? path : m_wpsBase + path;
    QGuiApplication::clipboard()->setText(full);
    notify(this, m_wpsBase.isEmpty() ? QStringLiteral("已复制路径（通道未启动）")
                                     : QStringLiteral("推送地址已复制"),
           m_wpsBase.isEmpty()
               ? QStringLiteral("先点「启动通道」，再复制一次就是完整地址：\n\n%1").arg(path)
               : QStringLiteral("填到 WPS 表单 → 设置 → 数据推送（= 后补上 WPS 弹窗里的数字）：\n\n%1")
                     .arg(full));
}

void MainWindow::deleteWpsFormRow(qint64 id)
{
    Repository *repository = m_controller->repository();
    if (!repository)
        return;
    if (QMessageBox::question(this, QStringLiteral("删除表单"),
                              QStringLiteral("删除后该表单的推送令牌立即失效，确定？"))
        != QMessageBox::Yes)
        return;
    QString error;
    if (!repository->deleteWpsForm(id, &error)) {
        notify(this, QStringLiteral("删除失败"), error);
        return;
    }
    refreshWpsForms();
    statusBar()->showMessage(QStringLiteral("已删除，令牌失效"), 2000);
}

void MainWindow::onAddWpsForm()
{
    Repository *repository = m_controller->repository();
    if (!repository)
        return;

    // 通道没就绪就先拉起来，就绪后自动继续建表单：一个动作完成两件事
    if (m_wpsBase.isEmpty()) {
        startTunnel(true);
        return;
    }

    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("新建表单"),
                                               QStringLiteral("表单名称（例如 0784班打卡）"),
                                               QLineEdit::Normal,
                                               QStringLiteral("WPS 签到表单"), &ok);
    if (!ok || name.trimmed().isEmpty())
        return;

    QByteArray raw(24, 0);
    for (int i = 0; i < raw.size(); ++i)
        raw[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
    const QString token = QString::fromLatin1(raw.toHex());

    QString error;
    qint64 newId = 0;
    if (!repository->createWpsForm(name.trimmed(), token, &newId, &error)) {
        notify(this, QStringLiteral("新建失败"), error);
        return;
    }
    repository->setSetting(QStringLiteral("wps.publicBase"), m_wpsBase, &error);

    // A 方案：令牌在路径里，末尾预置 ?bind_code= 等用户补 WPS 弹窗里的数字
    const QString full = m_wpsBase
        + QStringLiteral("/api/integrations/wps/webhook/") + token
        + QStringLiteral("?bind_code=");
    QGuiApplication::clipboard()->setText(full);
    refreshWpsForms();
    notify(this, QStringLiteral("表单已就绪，推送地址已复制"),
           QStringLiteral("粘到 WPS 表单 → 设置 → 数据推送。\n\n"
                          "注意：= 后面补上弹窗里显示的那串数字，再点「校验并绑定」：\n\n%1")
               .arg(full));
}







QString MainWindow::currentProfile() const
{
    if (!m_profileBox)
        return QStringLiteral("local");
    const QString value = m_profileBox->currentData().toString();
    return value.isEmpty() ? QStringLiteral("local") : value;
}

void MainWindow::applyProfile(const QString &profile, bool applyDefaults)
{
    const bool isPublic = profile.compare(QStringLiteral("public"), Qt::CaseInsensitive) == 0;

    // 档位决定监听参数与站点模式，避免"公网审核却开着登录页"这类错配。
    // 只有用户主动切档位才套默认值；启动时保留 config.json 里的地址与端口。
    if (applyDefaults) {
        if (isPublic) {
            m_hostEdit->setText(QStringLiteral("0.0.0.0"));
            m_portSpin->setValue(80);
            m_controller->setSiteMode(QStringLiteral("review"));
        } else {
            m_hostEdit->setText(QStringLiteral("127.0.0.1"));
            m_portSpin->setValue(8080);
            m_controller->setSiteMode(QStringLiteral("app"));
        }
    }

    if (m_profileHint) {
        m_profileHint->setText(isPublic ? QStringLiteral("公网审核 · 只开 /space/")
                                        : QStringLiteral("本地测试 · 完整应用"));
    }

    // 运行中不允许改监听参数，避免"看着改了其实没生效"
    const bool running = m_controller && m_controller->serviceRunning();
    m_hostEdit->setEnabled(!running);
    m_portSpin->setEnabled(!running);
    m_profileBox->setEnabled(!running);
}

void MainWindow::startService()
{
    qInfo().noquote() << QStringLiteral("[ui] 启动服务：开始 %1").arg(UiWatchdog::stamp());
    if (!m_controller->databaseOpen()) {
        notify(this, QStringLiteral("无法启动"),
               QStringLiteral("数据库未打开，请检查 data 目录后重启控制台。"));
        return;
    }

    const QString host = m_hostEdit->text().trimmed();
    const quint16 port = static_cast<quint16>(m_portSpin->value());

    QString error;
    if (!m_controller->startService(host, port, &error)) {
        QString hint = QStringLiteral("常见原因：端口被占用，或地址格式不正确（可用 0.0.0.0）。");
        if (port == 80) {
            hint = QStringLiteral(
                "80 端口被占用——通常说明「公网审核站」已经在运行了"
                "（由 scripts\\review-site.ps1 常驻守护托管）。\n\n"
                "审核站不需要在这里手动启动；要测试签到网站，"
                "请把上面的「模式」切到「本地测试」，用 8080 端口启动。");
        }
        QMessageBox::critical(this, QStringLiteral("启动失败"),
                              QStringLiteral("监听 %1:%2 失败：\n%3\n\n%4")
                                  .arg(host)
                                  .arg(port)
                                  .arg(error, hint));
        return;
    }

    // 记住本次使用的监听参数与档位（不再强制开启"自动启动"）
    AppSettings settings = AppSettings::load(m_paths);
    settings.host = host;
    settings.port = port;
    settings.profile = currentProfile();
    settings.siteMode = m_controller->siteMode();
    QString saveError;
    if (!settings.save(m_paths, &saveError))
        qWarning().noquote() << "保存监听参数失败：" << saveError;
}

void MainWindow::stopService()
{
    qInfo().noquote() << QStringLiteral("[ui] 停止服务：开始 %1").arg(UiWatchdog::stamp());
    m_controller->stopService();
    qInfo().noquote() << QStringLiteral("[ui] 停止服务：结束 %1").arg(UiWatchdog::stamp());
}

void MainWindow::onServiceStateChanged(bool running)
{
    // 二合一按钮：运行中显示「停止」，停止时显示「一键启动」
    m_startButton->setText(running ? QStringLiteral("■  停止服务")
                                   : QStringLiteral("▶  一键启动服务"));
    m_startButton->setObjectName(running ? QString() : QStringLiteral("primary"));
    m_startButton->style()->unpolish(m_startButton);
    m_startButton->style()->polish(m_startButton);
    m_hostEdit->setEnabled(!running);
    m_portSpin->setEnabled(!running);
    if (m_profileBox)
        m_profileBox->setEnabled(!running);
    updateStatusBar();
    onRefreshOverview();
}

void MainWindow::updateStatusBar()
{
    const bool running = m_controller->serviceRunning();
    m_statusService->setText(running
                                 ? QStringLiteral("● 服务运行中 · %1").arg(serviceUrl())
                                 : QStringLiteral("○ 服务未启动"));
    m_statusService->setStyleSheet(
        running ? QStringLiteral("color:%1;font-weight:700;").arg(QString::fromLatin1(theme::kLeafDeep))
                : QStringLiteral("color:%1;").arg(QString::fromLatin1(theme::kInk3)));
    m_statusRequests->setText(QStringLiteral("请求 %1 次 · 错误 %2 次")
                                  .arg(ServerRuntime::instance().requestCount())
                                  .arg(ServerRuntime::instance().errorCount()));
    m_statusDb->setText(QStringLiteral("数据库：%1").arg(QFileInfo(m_paths.dbPath).fileName()));
    // 档位提示跟着真实输入框走，避免「显示 8080、实际用 8089」这种误会
    if (m_profileHint && m_hostEdit && m_portSpin) {
        m_profileHint->setText(QStringLiteral("%1 · %2:%3")
                                   .arg(currentProfile() == QLatin1String("public")
                                            ? QStringLiteral("公网审核")
                                            : QStringLiteral("本地测试"),
                                        m_hostEdit->text().trimmed(),
                                        QString::number(m_portSpin->value())));
    }
}

void MainWindow::onRefreshOverview()
{
    Repository *repository = m_controller->repository();
    if (!repository) {
        m_statStudents->setText(QStringLiteral("—"));
        m_statSessions->setText(QStringLiteral("—"));
        m_statRecords->setText(QStringLiteral("—"));
        m_statUsers->setText(QStringLiteral("—"));
        m_overviewLatest->setText(QStringLiteral("数据库未打开"));
        return;
    }

    const QJsonObject overview = repository->overview();
    m_statStudents->setText(QString::number(overview.value(QStringLiteral("students")).toInt()));
    m_statSessions->setText(QString::number(overview.value(QStringLiteral("sessions")).toInt()));
    m_statRecords->setText(
        QString::number(overview.value(QStringLiteral("attendanceRecords")).toInt()));
    m_statUsers->setText(QString::number(overview.value(QStringLiteral("users")).toInt()));

    const QJsonObject latest = overview.value(QStringLiteral("latestSession")).toObject();
    if (latest.isEmpty()) {
        m_overviewLatest->setText(QStringLiteral("还没有任何场次"));
    } else {
        m_overviewLatest->setText(
            QStringLiteral("<b style='font-size:15px'>%1 %2</b><br/>"
                           "到场 %3 / %4 人 · 请假 %5 · 特殊情况 %6 · 出勤率 <b>%7%</b>")
                .arg(latest.value(QStringLiteral("date")).toString(),
                     latest.value(QStringLiteral("course")).toString())
                .arg(latest.value(QStringLiteral("present")).toInt())
                .arg(latest.value(QStringLiteral("total")).toInt())
                .arg(latest.value(QStringLiteral("leave")).toInt())
                .arg(latest.value(QStringLiteral("special")).toInt())
                .arg(latest.value(QStringLiteral("rate")).toDouble(), 0, 'f', 1));
    }

    const ServerRuntime &runtime = ServerRuntime::instance();
    m_overviewService->setText(
        QStringLiteral("状态：%1<br/>监听：%2<br/>已运行：%3<br/>"
                       "请求 %4 次（错误 %5）<br/>版本：%6")
            .arg(m_controller->serviceRunning() ? QStringLiteral("<b>运行中</b>")
                                                : QStringLiteral("已停止"))
            .arg(m_controller->serviceRunning()
                     ? QStringLiteral("%1:%2").arg(m_controller->serviceHost()).arg(
                           m_controller->servicePort())
                     : QStringLiteral("—"))
            .arg(QStringLiteral("%1 分钟").arg(runtime.uptimeSeconds() / 60))
            .arg(runtime.requestCount())
            .arg(runtime.errorCount())
            .arg(QString::fromLatin1(kAppVersion)));
}

void MainWindow::onOpenBrowser()
{
    // ShellExecute 在个别环境下会阻塞数秒；埋点便于和看门狗日志对照定位
    qInfo().noquote() << QStringLiteral("[ui] 打开浏览器：开始 %1").arg(UiWatchdog::stamp());
    if (!m_controller->serviceRunning()) {
        notify(this, QStringLiteral("服务未启动"),
               QStringLiteral("请先点击「一键启动服务」。"));
        return;
    }
    QDesktopServices::openUrl(QUrl(serviceUrl()));
    qInfo().noquote() << QStringLiteral("[ui] 打开浏览器：结束 %1").arg(UiWatchdog::stamp());
}

void MainWindow::onCopyAddress()
{
    QGuiApplication::clipboard()->setText(serviceUrl());
    statusBar()->showMessage(QStringLiteral("已复制：%1").arg(serviceUrl()), 2500);
}

void MainWindow::onBackup()
{
    qInfo().noquote() << QStringLiteral("[ui] 备份数据库：开始 %1").arg(UiWatchdog::stamp());
    QString saved;
    QString error;
    if (!m_controller->backupDatabase(&saved, &error)) {
        notify(this, QStringLiteral("备份失败"), error);
        return;
    }
    notify(this, QStringLiteral("备份完成"), QStringLiteral("已保存到：\n") + saved);
}

void MainWindow::onPurgeTokens()
{
    if (!m_controller->databaseOpen())
        return;
    auth::SessionManager sessions(*m_controller->database());
    const int removed = sessions.purgeExpiredTokens();
    qInfo().noquote() << "清理过期登录凭证：" << removed << "条";
    notify(this, QStringLiteral("清理完成"),
           QStringLiteral("已删除 %1 条过期登录凭证").arg(removed));
}

void MainWindow::onSaveSettings()
{
    Repository *repository = m_controller->repository();
    if (!repository)
        return;

    QString error;
    const QVector<QPair<QString, QString>> items = {
        {QStringLiteral("class.name"), m_className->text().trimmed()},
        {QStringLiteral("class.term"), m_classTerm->text().trimmed()},
        {QStringLiteral("class.course"), m_classCourse->text().trimmed()},
        {QStringLiteral("class.timeLabel"), m_classTimeLabel->text().trimmed()},
        {QStringLiteral("site.accessCode"),
         m_accessCode ? m_accessCode->text().trimmed() : QString()},
        {QStringLiteral("session.defaultStatus"),
         m_seedStatusBox ? m_seedStatusBox->currentData().toString() : QStringLiteral("present")},
    };
    for (const auto &item : items) {
        if (!repository->setSetting(item.first, item.second, &error)) {
            notify(this, QStringLiteral("保存失败"), error);
            return;
        }
    }
    qInfo().noquote() << "班级信息已更新";
    statusBar()->showMessage(QStringLiteral("设置已保存"), 2500);
}

void MainWindow::onOpenAttendance(qint64 sessionId)
{
    if (m_nav->currentRow() != RowAttendance)
        m_nav->setCurrentRow(RowAttendance);  // 切页时会顺带 reloadSessions
    m_attendancePage->reloadSessions();
    m_attendancePage->selectSession(sessionId);
}

} // namespace ov::ui
