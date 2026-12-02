// ============================================================
// ui/watchdog.cpp
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#include "watchdog.h"

#include "core/logging.h"

#include <QDateTime>

namespace ov::ui {

namespace {
qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}
} // namespace

UiWatchdog &UiWatchdog::instance()
{
    static UiWatchdog watchdog;
    return watchdog;
}

void UiWatchdog::beat()
{
    m_lastBeatMs.store(nowMs());
}

QString UiWatchdog::stamp()
{
    return QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz"));
}

void UiWatchdog::stop()
{
    m_stopping.store(true);
    if (isRunning()) {
        if (!wait(2000))
            terminate();
    }
}

void UiWatchdog::run()
{
    constexpr qint64 kCheckMs = 500;
    constexpr qint64 kStallThresholdMs = 2000;

    m_lastBeatMs.store(nowMs());
    while (!m_stopping.load()) {
        msleep(kCheckMs);
        if (m_stopping.load())
            break;

        const qint64 now = nowMs();
        const qint64 last = m_lastBeatMs.load();
        const qint64 idle = now - last;

        if (idle > kStallThresholdMs) {
            if (!m_warned) {
                m_warned = true;
                m_stallStartMs = last;
                qWarning().noquote()
                    << QStringLiteral("UI 线程疑似阻塞：已 %1 秒未响应（最后心跳 %2）")
                           .arg(idle / 1000)
                           .arg(QDateTime::fromMSecsSinceEpoch(last).toString(
                               QStringLiteral("HH:mm:ss.zzz")));
            }
        } else if (m_warned) {
            m_warned = false;
            const qint64 stalled = now - m_stallStartMs;
            qWarning().noquote()
                << QStringLiteral("UI 线程已恢复：本次阻塞约 %1 ms").arg(stalled);
        }
    }
}

} // namespace ov::ui
