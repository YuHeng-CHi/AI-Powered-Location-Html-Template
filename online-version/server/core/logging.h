// ============================================================
// core/logging.h
// 职责：基础设施：运行配置、日志、运行时状态
// 约定：全局单例需线程安全，测试可通过 reset 钩子重置
// ============================================================
#pragma once

#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QtGlobal>

namespace ov {

/// qInstallMessageHandler 的目标函数（实现见 logging.cpp）。
void ovLogMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message);

/// 日志级别（与 QtMsgType 一一对应，便于 qDebug/qInfo/qWarning 直接落到同一通道）。
enum class LogLevel { Debug = 0, Info = 1, Warning = 2, Critical = 3, Fatal = 4 };

QString logLevelName(LogLevel level);
LogLevel logLevelFromName(const QString &name);

/// 一条日志记录：序号用于前端/桌面端增量拉取（after=<sequence>）。
struct LogEntry
{
    qint64 sequence = 0;
    QDateTime time;
    LogLevel level = LogLevel::Info;
    QString category;
    QString message;

    QString timeText() const;   ///< "2026-12-01 10:03:40.123"
    QString levelText() const;  ///< "INFO" / "WARN" / "ERROR" ...
    /// 单行文本形式，用于文件、桌面日志面板与 /api/admin/logs。
    QString toLine() const;
};

/// 进程内日志总线：接管 qDebug/qInfo/qWarning，同时写入内存环形缓冲与按天滚动的日志文件。
/// GUI 控制台通过 entryAdded 信号实时刷新；Web 后台通过 /api/admin/logs 增量拉取。
class LogHub : public QObject {
    Q_OBJECT
public:
    static LogHub &instance();
    ~LogHub() override;

    /// 安装 Qt 消息处理器并开始写文件。logDirectory 为空时只保留内存缓冲。
    void install(const QString &logDirectory);
    void uninstall();

    /// 环形缓冲快照（时间升序）。
    QList<LogEntry> recent(int maxEntries = 500) const;
    /// 序号大于 afterSequence 的记录（增量拉取，最多 maxEntries 条）。
    QList<LogEntry> since(qint64 afterSequence, int maxEntries) const;
    qint64 lastSequence() const;
    /// 至少保留 level 及以上的记录（用于过滤历史缓冲）。
    static bool levelAtLeast(LogLevel entryLevel, LogLevel threshold);

    QString logDirectory() const;
    QString currentFilePath() const;
    int capacity() const { return m_capacity; }
    void setCapacity(int capacity);

signals:
    void entryAdded(const ov::LogEntry &entry);

private:
    LogHub();
    void append(LogLevel level, const QString &category, const QString &message);
    void writeToFile(const LogEntry &entry);
    bool rotateIfNeeded(const QDate &today);

    friend void ovLogMessageHandler(QtMsgType type, const QMessageLogContext &context,
                                    const QString &message);

    mutable QMutex m_mutex;
    QList<LogEntry> m_entries;
    int m_capacity = 4000;
    qint64 m_sequence = 0;
    QFile m_file;
    QDate m_fileDate;
    QString m_logDirectory;
    bool m_installed = false;
    QtMessageHandler m_previousHandler = nullptr;
};

/// 一次性初始化（main() 尽早调用）：安装日志总线 + 统一时区 + 元类型注册。
void installLogging(const QString &logDirectory);

} // namespace ov

Q_DECLARE_METATYPE(ov::LogEntry)
