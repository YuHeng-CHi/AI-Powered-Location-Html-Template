// ============================================================
// ui/watchdog.h
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#pragma once

// ============================================================
// UI 看门狗：检测界面线程是否被"卡住"。
//
// 背景：桌面端曾经出现过 Windows AppHang（窗口 5 秒不响应被系统结束），
// 但事后没有任何现场信息。这个看门狗每 500ms 检查一次界面心跳：
// 心跳停了超过 2 秒就写一条警告日志，恢复后再写一条耗时。
// 这样下一次真的卡住时，日志里能直接看到"卡了多久、卡在哪段时间"，
// 配合各操作前后的埋点（开始 / 结束）就能锁定阻塞调用。
// ============================================================

#include <QThread>

#include <atomic>

namespace ov::ui {

class UiWatchdog : public QThread {
    Q_OBJECT
public:
    static UiWatchdog &instance();

    /// 由界面线程的定时器驱动（每 500ms 调一次）。
    void beat();
    /// 记录一次"可疑阻塞"操作的开始/结束（用于和心跳日志对照）。
    static QString stamp();

    void stop();

protected:
    void run() override;

private:
    UiWatchdog() = default;

    std::atomic<qint64> m_lastBeatMs{0};
    std::atomic<bool> m_stopping{false};
    bool m_warned = false;
    qint64 m_stallStartMs = 0;
};

} // namespace ov::ui
