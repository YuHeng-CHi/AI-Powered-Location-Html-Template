// ============================================================
// ui/log_panel.cpp
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#include "log_panel.h"

#include "dialogs.h"
#include "theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollBar>
#include <QTextStream>
#include <QVBoxLayout>

namespace ov::ui {

namespace {

QString htmlEscape(const QString &text)
{
    return text.toHtmlEscaped();
}

QString levelColor(const QString &level)
{
    if (level == QLatin1String("DEBUG"))
        return QStringLiteral("#7c93a8");
    if (level == QLatin1String("INFO"))
        return QStringLiteral("#6fd3b8");
    if (level == QLatin1String("WARN"))
        return QStringLiteral("#f3c161");
    return QStringLiteral("#ff8a73");
}

} // namespace

LogPanel::LogPanel(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto *toolbar = new QHBoxLayout;
    toolbar->setSpacing(8);

    m_level = new QComboBox(this);
    m_level->addItems({QStringLiteral("全部级别"), QStringLiteral("INFO 及以上"),
                       QStringLiteral("WARN 及以上"), QStringLiteral("ERROR 及以上")});
    toolbar->addWidget(m_level);

    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(QStringLiteral("按关键字过滤（回车重新加载历史）"));
    toolbar->addWidget(m_filter, 1);

    m_pause = new QPushButton(QStringLiteral("暂停"), this);
    auto *clear = new QPushButton(QStringLiteral("清屏"), this);
    auto *save = new QPushButton(QStringLiteral("另存为…"), this);
    m_autoScroll = new QCheckBox(QStringLiteral("自动滚动"), this);
    m_autoScroll->setChecked(true);
    toolbar->addWidget(m_pause);
    toolbar->addWidget(clear);
    toolbar->addWidget(save);
    toolbar->addWidget(m_autoScroll);
    layout->addLayout(toolbar);

    m_view = new QPlainTextEdit(this);
    m_view->setObjectName(QStringLiteral("logView"));
    m_view->setReadOnly(true);
    m_view->setMaximumBlockCount(4000);
    m_view->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    QFont mono(monoFontFamily());
    mono.setPointSizeF(9.5);
    m_view->setFont(mono);
    layout->addWidget(m_view, 1);

    m_meta = new QLabel(this);
    m_meta->setObjectName(QStringLiteral("hint"));
    layout->addWidget(m_meta);

    connect(m_pause, &QPushButton::clicked, this, &LogPanel::onTogglePause);
    connect(clear, &QPushButton::clicked, this, &LogPanel::onClear);
    connect(save, &QPushButton::clicked, this, &LogPanel::onSave);
    connect(m_filter, &QLineEdit::returnPressed, this, &LogPanel::onRefreshHistory);
    connect(m_level, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &LogPanel::onRefreshHistory);
    connect(&LogHub::instance(), &LogHub::entryAdded, this, &LogPanel::onEntryAdded);

    onRefreshHistory();
}

LogLevel LogPanel::threshold() const
{
    switch (m_level->currentIndex()) {
    case 1: return LogLevel::Info;
    case 2: return LogLevel::Warning;
    case 3: return LogLevel::Critical;
    default: return LogLevel::Debug;
    }
}

bool LogPanel::passes(const LogEntry &entry) const
{
    if (!LogHub::levelAtLeast(entry.level, threshold()))
        return false;
    const QString filter = m_filter->text().trimmed();
    if (filter.isEmpty())
        return true;
    return entry.toLine().contains(filter, Qt::CaseInsensitive);
}

void LogPanel::appendEntry(const LogEntry &entry)
{
    const QString color = levelColor(entry.levelText());
    QString html = QStringLiteral("<span style='color:#6f8ea8'>%1</span> "
                                  "<span style='color:%2;font-weight:700'>%3</span> ")
                       .arg(htmlEscape(entry.timeText()), color, htmlEscape(entry.levelText()));
    if (!entry.category.isEmpty() && entry.category != QLatin1String("default")) {
        html += QStringLiteral("<span style='color:#4f7ea8'>[%1]</span> ")
                    .arg(htmlEscape(entry.category));
    }
    html += QStringLiteral("<span>%1</span>").arg(htmlEscape(entry.message));
    m_view->appendHtml(html);
    ++m_shown;
}

void LogPanel::onEntryAdded(const LogEntry &entry)
{
    if (m_paused)
        return;
    // 构造前产生的日志已由 onRefreshHistory 载入；信号是队列投递的，会重放这些旧条目
    if (entry.sequence <= m_lastSequence)
        return;
    m_lastSequence = entry.sequence;
    if (!passes(entry))
        return;
    appendEntry(entry);
    if (m_autoScroll->isChecked()) {
        auto *bar = m_view->verticalScrollBar();
        bar->setValue(bar->maximum());
    }
    m_meta->setText(QStringLiteral("已显示 %1 行 · 日志文件：%2")
                        .arg(m_shown)
                        .arg(LogHub::instance().currentFilePath()));
}

void LogPanel::onRefreshHistory()
{
    m_view->clear();
    m_shown = 0;
    const QList<LogEntry> entries = LogHub::instance().recent(1200);
    for (const LogEntry &entry : entries) {
        if (passes(entry))
            appendEntry(entry);
    }
    m_lastSequence = LogHub::instance().lastSequence();
    auto *bar = m_view->verticalScrollBar();
    bar->setValue(bar->maximum());
    m_meta->setText(QStringLiteral("已显示 %1 行 · 日志目录：%2")
                        .arg(m_shown)
                        .arg(LogHub::instance().logDirectory()));
}

void LogPanel::onTogglePause()
{
    m_paused = !m_paused;
    m_pause->setText(m_paused ? QStringLiteral("继续") : QStringLiteral("暂停"));
    m_pause->setObjectName(m_paused ? QStringLiteral("primary") : QString());
    m_pause->setStyleSheet(m_paused
                               ? QStringLiteral("background:#2a9d8f;border-color:#2a9d8f;color:#fff;")
                               : QString());
}

void LogPanel::onClear()
{
    m_view->clear();
    m_shown = 0;
    m_meta->setText(QStringLiteral("已清屏（日志文件不受影响）"));
}

void LogPanel::onSave()
{
    const QString defaultName = QStringLiteral("server-log-%1.txt")
                                    .arg(QDateTime::currentDateTime().toString(
                                        QStringLiteral("yyyyMMdd-HHmmss")));
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("另存日志"),
                                                      defaultName,
                                                      QStringLiteral("文本文件 (*.txt *.log)"));
    if (path.isEmpty())
        return;

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        notify(this, QStringLiteral("保存失败"), QStringLiteral("无法写入文件：") + path);
        return;
    }
    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    stream << m_view->toPlainText();
    file.commit();
    m_meta->setText(QStringLiteral("已另存为：%1").arg(path));
}

} // namespace ov::ui
