// ============================================================
// core/logging.cpp
// 职责：基础设施：运行配置、日志、运行时状态
// 约定：全局单例需线程安全，测试可通过 reset 钩子重置
// ============================================================
#include "logging.h"

#include <QCoreApplication>
#include <QDir>
#include <QLocale>
#include <QTextStream>
#include <QThread>

#include <cstdio>

namespace {

/// 消息处理器内部再次打日志会无限递归：用线程局部标记挡一层。
thread_local bool g_inHandler = false;

QDateTime localNow()
{
    return QDateTime::currentDateTime();
}

QString categoryOf(const QMessageLogContext &context)
{
    if (context.category && *context.category)
        return QString::fromUtf8(context.category);
    return QStringLiteral("default");
}

} // namespace

namespace ov {

QString logLevelName(LogLevel level)
{
    switch (level) {
    case LogLevel::Debug: return QStringLiteral("DEBUG");
    case LogLevel::Info: return QStringLiteral("INFO");
    case LogLevel::Warning: return QStringLiteral("WARN");
    case LogLevel::Critical: return QStringLiteral("ERROR");
    case LogLevel::Fatal: return QStringLiteral("FATAL");
    }
    return QStringLiteral("INFO");
}

LogLevel logLevelFromName(const QString &name)
{
    const QString key = name.trimmed().toLower();
    if (key == QLatin1String("debug"))
        return LogLevel::Debug;
    if (key == QLatin1String("warn") || key == QLatin1String("warning"))
        return LogLevel::Warning;
    if (key == QLatin1String("error") || key == QLatin1String("critical"))
        return LogLevel::Critical;
    if (key == QLatin1String("fatal"))
        return LogLevel::Fatal;
    return LogLevel::Info;
}

QString LogEntry::timeText() const
{
    return time.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

QString LogEntry::levelText() const
{
    return logLevelName(level);
}

QString LogEntry::toLine() const
{
    const QString cat = category.isEmpty() ? QStringLiteral("default") : category;
    return QStringLiteral("%1 [%2] <%3> %4")
        .arg(timeText(), levelText(), cat, message);
}

LogHub &LogHub::instance()
{
    static LogHub hub;
    return hub;
}

LogHub::LogHub() = default;

LogHub::~LogHub()
{
    uninstall();
}

bool LogHub::levelAtLeast(LogLevel entryLevel, LogLevel threshold)
{
    return static_cast<int>(entryLevel) >= static_cast<int>(threshold);
}

void LogHub::install(const QString &logDirectory)
{
    {
        QMutexLocker locker(&m_mutex);
        m_logDirectory = logDirectory;
        if (!m_logDirectory.isEmpty() && !m_file.isOpen()) {
            QDir().mkpath(m_logDirectory);
            rotateIfNeeded(QDate::currentDate());
        }
    }

    if (!m_installed) {
        m_previousHandler = qInstallMessageHandler(&ovLogMessageHandler);
        m_installed = true;
    }
}

void LogHub::uninstall()
{
    if (m_installed) {
        qInstallMessageHandler(m_previousHandler);
        m_previousHandler = nullptr;
        m_installed = false;
    }
    QMutexLocker locker(&m_mutex);
    if (m_file.isOpen()) {
        m_file.flush();
        m_file.close();
    }
}

void LogHub::setCapacity(int capacity)
{
    QMutexLocker locker(&m_mutex);
    m_capacity = qBound(100, capacity, 50000);
    while (m_entries.size() > m_capacity)
        m_entries.removeFirst();
}

QString LogHub::logDirectory() const
{
    QMutexLocker locker(&m_mutex);
    return m_logDirectory;
}

QString LogHub::currentFilePath() const
{
    QMutexLocker locker(&m_mutex);
    return m_file.isOpen() ? m_file.fileName() : QString();
}

qint64 LogHub::lastSequence() const
{
    QMutexLocker locker(&m_mutex);
    return m_sequence;
}

QList<LogEntry> LogHub::recent(int maxEntries) const
{
    QMutexLocker locker(&m_mutex);
    const int count = qBound(0, maxEntries, m_entries.size());
    return m_entries.mid(m_entries.size() - count);
}

QList<LogEntry> LogHub::since(qint64 afterSequence, int maxEntries) const
{
    QMutexLocker locker(&m_mutex);
    QList<LogEntry> result;
    const int limit = qMax(1, maxEntries);
    for (int i = m_entries.size() - 1; i >= 0; --i) {
        if (m_entries.at(i).sequence > afterSequence) {
            if (result.size() >= limit)
                break;
            result.prepend(m_entries.at(i));
        } else {
            break;
        }
    }
    return result;
}

bool LogHub::rotateIfNeeded(const QDate &today)
{
    if (m_logDirectory.isEmpty())
        return false;
    if (m_file.isOpen() && m_fileDate == today)
        return true;

    if (m_file.isOpen()) {
        m_file.flush();
        m_file.close();
    }
    m_fileDate = today;
    const QString path = QDir(m_logDirectory)
                             .filePath(QStringLiteral("server-%1.log")
                                           .arg(today.toString(QStringLiteral("yyyyMMdd"))));
    m_file.setFileName(path);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        std::fprintf(stderr, "[log] cannot open %s\n", qPrintable(path));
        return false;
    }
    return true;
}

void LogHub::writeToFile(const LogEntry &entry)
{
    if (m_logDirectory.isEmpty())
        return;
    if (!rotateIfNeeded(entry.time.date()))
        return;
    m_file.write(entry.toLine().toUtf8());
    m_file.write("\n");
    m_file.flush();
}

void LogHub::append(LogLevel level, const QString &category, const QString &message)
{
    LogEntry entry;
    entry.level = level;
    entry.category = category;
    entry.message = message;

    {
        QMutexLocker locker(&m_mutex);
        entry.sequence = ++m_sequence;
        entry.time = localNow();
        m_entries.append(entry);
        while (m_entries.size() > m_capacity)
            m_entries.removeFirst();
        writeToFile(entry);
    }

    // 文件与缓冲都写完之后再广播，界面读到的一定是已落盘的内容。
    QMetaObject::invokeMethod(
        this,
        [this, entry]() { emit entryAdded(entry); },
        Qt::QueuedConnection);
}

/// qInstallMessageHandler 的目标函数（必须是普通函数，不能是成员函数）。
void ovLogMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (g_inHandler) {
        std::fprintf(stderr, "%s\n", qPrintable(message));
        return;
    }
    g_inHandler = true;

    LogLevel level = LogLevel::Info;
    switch (type) {
    case QtDebugMsg: level = LogLevel::Debug; break;
    case QtInfoMsg: level = LogLevel::Info; break;
    case QtWarningMsg: level = LogLevel::Warning; break;
    case QtCriticalMsg: level = LogLevel::Critical; break;
    case QtFatalMsg: level = LogLevel::Fatal; break;
    }

    LogHub::instance().append(level, categoryOf(context), message);

    // 控制台仍然可见（headless 部署靠它看现场）
    std::fprintf(type == QtDebugMsg ? stdout : stderr, "%s\n", message.toUtf8().constData());

    g_inHandler = false;

    if (type == QtFatalMsg)
        std::abort();
}

void installLogging(const QString &logDirectory)
{
    qRegisterMetaType<ov::LogEntry>("ov::LogEntry");
    LogHub::instance().install(logDirectory);
}

} // namespace ov
