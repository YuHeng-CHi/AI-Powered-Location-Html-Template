// ============================================================
// ui/log_panel.h
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#pragma once

#include "core/logging.h"

#include <QWidget>

class QComboBox;
class QCheckBox;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QLabel;

namespace ov::ui {

/// 可视化日志面板：实时接收 LogHub 的日志，支持级别过滤、关键字过滤、暂停与另存为。
class LogPanel : public QWidget {
    Q_OBJECT
public:
    explicit LogPanel(QWidget *parent = nullptr);

private slots:
    void onEntryAdded(const ov::LogEntry &entry);
    void onTogglePause();
    void onClear();
    void onSave();
    void onRefreshHistory();

private:
    bool passes(const LogEntry &entry) const;
    void appendEntry(const LogEntry &entry);
    LogLevel threshold() const;

    QComboBox *m_level = nullptr;
    QLineEdit *m_filter = nullptr;
    QPlainTextEdit *m_view = nullptr;
    QPushButton *m_pause = nullptr;
    QCheckBox *m_autoScroll = nullptr;
    QLabel *m_meta = nullptr;
    bool m_paused = false;
    int m_shown = 0;
    qint64 m_lastSequence = 0;   ///< 已显示的最后一个序号，避免历史被重放两次
};

} // namespace ov::ui
