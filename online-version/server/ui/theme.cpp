// ============================================================
// ui/theme.cpp
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#include "theme.h"

#include <QFontDatabase>
#include <QStringList>

namespace ov::ui {

QString monoFontFamily()
{
    const QStringList candidates = {
        QStringLiteral("Cascadia Mono"),
        QStringLiteral("JetBrains Mono"),
        QStringLiteral("Consolas"),
        QStringLiteral("Courier New"),
    };
    const QStringList families = QFontDatabase::families();
    for (const QString &candidate : candidates) {
        if (families.contains(candidate))
            return candidate;
    }
    return QStringLiteral("monospace");
}

QString styleSheet()
{
    return QStringLiteral(R"qss(
QWidget {
    color: #1e3a52;
    font-family: "Microsoft YaHei UI", "PingFang SC", "Segoe UI", sans-serif;
    font-size: 13px;
}
QMainWindow, QDialog {
    background: #eef4f9;
}

/* ---------- 工具条 ---------- */
QToolBar {
    background: #ffffff;
    border: 0;
    border-bottom: 1px solid #dbe6f0;
    padding: 8px 12px;
    spacing: 8px;
}
QToolBar QLabel { color: #5b748c; font-size: 12px; }
QToolBar::separator {
    background: #e3ecf5;
    width: 1px;
    margin: 4px 8px;
}

/* ---------- 按钮 ---------- */
QPushButton {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-radius: 16px;
    padding: 7px 16px;
    min-height: 18px;
    color: #1e3a52;
    font-weight: 600;
}
QPushButton:hover { border-color: #5aa9e6; color: #2f7fc1; }
QPushButton:pressed { background: #f2f8fd; }
QPushButton:disabled { color: #a9bccd; border-color: #e6eef6; }
QPushButton#primary {
    background: #2a9d8f;
    border-color: #2a9d8f;
    color: #ffffff;
}
QPushButton#primary:hover { background: #1f7a6e; border-color: #1f7a6e; color: #ffffff; }
QPushButton#primary:disabled { background: #b8d8d3; border-color: #b8d8d3; }
QPushButton#danger { color: #b8402a; border-color: #f6d3ca; background: #fdeeea; }
QPushButton#danger:hover { background: #fbe2dc; }
QPushButton#gold { background: #f4a83d; border-color: #f4a83d; color: #43290a; }
QPushButton#gold:hover { background: #d98a1f; border-color: #d98a1f; color: #ffffff; }

/* ---------- 输入 ---------- */
QLineEdit, QSpinBox, QComboBox, QPlainTextEdit, QTextEdit {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-radius: 8px;
    padding: 6px 10px;
    selection-background-color: #bfe3f7;
    selection-color: #1e3a52;
}
QLineEdit:focus, QSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus, QTextEdit:focus {
    border-color: #5aa9e6;
}
QComboBox::drop-down { border: 0; width: 18px; }
QSpinBox { padding-right: 4px; }
QSpinBox::up-button, QSpinBox::down-button {
    width: 16px;
    border: 0;
    background: #f2f8fd;
}
QSpinBox::up-button:hover, QSpinBox::down-button:hover { background: #e2f0fb; }
QComboBox QAbstractItemView {
    border: 1px solid #dbe6f0;
    background: #ffffff;
    selection-background-color: #e6f4f1;
    selection-color: #1f7a6e;
    outline: 0;
}

/* ---------- 标签页 ---------- */
QTabWidget::pane {
    border: 1px solid #dbe6f0;
    border-radius: 12px;
    background: #ffffff;
    top: -1px;
}
QTabBar::tab {
    background: transparent;
    color: #5b748c;
    padding: 8px 16px;
    margin-right: 4px;
    border: 1px solid transparent;
    border-top-left-radius: 10px;
    border-top-right-radius: 10px;
    font-weight: 600;
}
QTabBar::tab:hover { color: #1e3a52; background: #eaf3fc; }
QTabBar::tab:selected {
    background: #ffffff;
    color: #1f7a6e;
    border: 1px solid #dbe6f0;
    border-bottom-color: #ffffff;
}

/* 嵌套子页签（签到记录/系统内部）：弱化为下划线式，与顶级页签拉开层级 */
QTabWidget#subTabs::pane {
    border: 0;
    background: transparent;
    top: 0;
}
QTabWidget#subTabs QTabBar::tab {
    padding: 6px 12px;
    margin-right: 2px;
    border: 0;
    border-bottom: 2px solid transparent;
    border-radius: 0;
    color: #5b748c;
    font-size: 12px;
    font-weight: 600;
}
QTabWidget#subTabs QTabBar::tab:hover { color: #1e3a52; background: transparent; }
QTabWidget#subTabs QTabBar::tab:selected {
    background: transparent;
    color: #1f7a6e;
    border: 0;
    border-bottom: 2px solid #2a9d8f;
}

/* 键盘焦点环：描边提示当前焦点 */
QPushButton:focus { border-color: #5aa9e6; }

/* ---------- 表格 ---------- */
QTableView, QTreeView {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-radius: 10px;
    gridline-color: #eaf1f7;
    selection-background-color: #e6f4f1;
    selection-color: #1e3a52;
    alternate-background-color: #fbfdff;
}
QHeaderView::section {
    background: #f7fafd;
    color: #5b748c;
    border: 0;
    border-bottom: 1px solid #dbe6f0;
    border-right: 1px solid #eaf1f7;
    padding: 7px 10px;
    font-size: 11px;
    font-weight: 700;
}
QTableView QTableCornerButton::section { background: #f7fafd; border: 0; }

QListWidget {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-radius: 10px;
    outline: 0;
    padding: 4px;
}
QListWidget::item {
    color: #5b748c;
    padding: 7px 10px;
    border-radius: 8px;
}
QListWidget::item:hover { background: #eef6fd; color: #1e3a52; }
QListWidget::item:selected { background: #e6f4f1; color: #1f7a6e; font-weight: 700; }

/* ---------- 其它 ---------- */
QLabel#pageTitle { font-size: 17px; font-weight: 800; color: #1e3a52; }
QLabel#pageSub { color: #5b748c; font-size: 12px; }
QLabel#sectionTitle { font-size: 13px; font-weight: 700; color: #1e3a52; }
QLabel#hint { color: #93a9bd; font-size: 11px; }
QFrame#card {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-radius: 12px;
}
QFrame#statCard {
    background: #ffffff;
    border: 1px solid #dbe6f0;
    border-left: 3px solid #2a9d8f;
    border-radius: 12px;
}
QLabel#statTitle { color: #5b748c; font-size: 12px; font-weight: 600; }
QLabel#statValue {
    color: #1e3a52;
    font-size: 26px;
    font-weight: 800;
    font-family: "Cascadia Mono", "JetBrains Mono", "Consolas", monospace;
}
QLabel#statHint { color: #93a9bd; font-size: 11px; }
QGroupBox {
    border: 1px solid #dbe6f0;
    border-radius: 12px;
    margin-top: 14px;
    padding: 14px 12px 12px;
    background: #ffffff;
    font-weight: 700;
}
QGroupBox::title {
    subcontrol-origin: margin;
    left: 12px;
    padding: 0 6px;
    color: #1e3a52;
}
QSplitter::handle { background: #e3ecf5; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #c9dbe9; border-radius: 5px; min-height: 28px; }
QScrollBar::handle:vertical:hover { background: #a9c4da; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: #c9dbe9; border-radius: 5px; min-width: 28px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QStatusBar {
    background: #ffffff;
    border-top: 1px solid #dbe6f0;
    color: #5b748c;
    padding: 3px 12px;
    font-size: 12px;
}
QStatusBar::item { border: 0; }
QPlainTextEdit#logView {
    background: #0f1720;
    color: #cfe0ee;
    border: 1px solid #1d2b3a;
    border-radius: 10px;
    font-size: 12px;
}
QToolTip {
    background: #1e3a52;
    color: #ffffff;
    border: 0;
    padding: 5px 8px;
    border-radius: 6px;
}
)qss");
}

} // namespace ov::ui
