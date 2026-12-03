// ============================================================
// ui/page_attendance.cpp
// 职责：Qt 页面：attendance 标签页
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#include "data_pages.h"
#include "page_common.h"

#include "dialogs.h"

#include "domain/checkin.h"
#include "service/checkin_service.h"
#include "service/integration_service.h"
#include "theme.h"

#include <QComboBox>
#include <QDate>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QTableWidget>
#include <QVBoxLayout>

// 本文件：考勤录入页（AttendancePage）
using namespace ov::ui::page;

namespace ov::ui {
// ============================================================
// 考勤录入
// ============================================================

AttendancePage::AttendancePage(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *toolbar = new QHBoxLayout;
    toolbar->setSpacing(8);
    m_session = new QComboBox(this);
    m_session->setMinimumWidth(260);
    toolbar->addWidget(m_session, 1);

    auto *reloadBtn = new QPushButton(QStringLiteral("载入"), this);
    auto *allPresent = new QPushButton(QStringLiteral("全部到场"), this);
    auto *allAbsent = new QPushButton(QStringLiteral("全部缺勤"), this);
    auto *allLeave = new QPushButton(QStringLiteral("全部请假"), this);
    m_save = new QPushButton(QStringLiteral("保存考勤"), this);
    m_save->setObjectName(QStringLiteral("primary"));
    m_save->setEnabled(false);
    for (QPushButton *button : {reloadBtn, allPresent, allAbsent, allLeave, m_save})
        toolbar->addWidget(button);
    layout->addLayout(toolbar);

    m_meta = new QLabel(this);
    m_meta->setObjectName(QStringLiteral("hint"));
    layout->addWidget(m_meta);

    m_table = new QTableWidget(this);
    prepareTable(m_table, {QStringLiteral("学号"), QStringLiteral("姓名"),
                           QStringLiteral("考勤状态"), QStringLiteral("备注")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(m_table, 1);

    connect(m_session, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &AttendancePage::onSessionChanged);
    connect(reloadBtn, &QPushButton::clicked, this, &AttendancePage::reloadSessions);
    connect(m_save, &QPushButton::clicked, this, &AttendancePage::onSave);
    connect(allPresent, &QPushButton::clicked, this, [this]() { onMarkAll(0); });
    connect(allAbsent, &QPushButton::clicked, this, [this]() { onMarkAll(3); });
    connect(allLeave, &QPushButton::clicked, this, [this]() { onMarkAll(1); });
}

void AttendancePage::setRepository(Repository *repository)
{
    m_repository = repository;
    reloadSessions();
}

void AttendancePage::reloadSessions()
{
    m_sessions.clear();
    m_session->blockSignals(true);
    m_session->clear();
    m_session->blockSignals(false);

    if (!m_repository) {
        m_meta->setText(QStringLiteral("数据库未打开"));
        return;
    }

    QString error;
    int total = 0;
    if (!m_repository->listSessions(200, 0, &m_sessions, &total, &error)) {
        m_meta->setText(QStringLiteral("读取场次失败：") + error);
        return;
    }
    if (m_sessions.isEmpty()) {
        m_meta->setText(QStringLiteral("还没有场次，请先到「考勤场次」新建"));
        m_table->setRowCount(0);
        return;
    }

    m_session->blockSignals(true);
    for (const SessionRow &row : m_sessions) {
        m_session->addItem(QStringLiteral("%1 · %2（%3/%4）")
                               .arg(row.date, row.course)
                               .arg(row.present)
                               .arg(row.total),
                           QVariant::fromValue<qint64>(row.id));
    }
    m_session->blockSignals(false);

    const qint64 target = m_sessionId > 0 ? m_sessionId : m_sessions.first().id;
    selectSession(target);
}

void AttendancePage::selectSession(qint64 sessionId)
{
    for (int i = 0; i < m_session->count(); ++i) {
        if (m_session->itemData(i).toLongLong() == sessionId) {
            m_session->blockSignals(true);
            m_session->setCurrentIndex(i);
            m_session->blockSignals(false);
            loadAttendance(sessionId);
            return;
        }
    }
    if (!m_sessions.isEmpty())
        loadAttendance(m_sessions.first().id);
}

void AttendancePage::onSessionChanged()
{
    const qint64 id = m_session->currentData().toLongLong();
    if (id <= 0 || id == m_sessionId)
        return;
    loadAttendance(id);
}

void AttendancePage::loadAttendance(qint64 sessionId)
{
    if (!m_repository)
        return;
    QString error;
    if (!m_repository->attendanceForSession(sessionId, &m_rows, &error)) {
        m_meta->setText(QStringLiteral("读取考勤失败：") + error);
        return;
    }
    m_sessionId = sessionId;
    m_dirty = false;
    m_save->setEnabled(false);

    m_table->setRowCount(m_rows.size());
    for (int i = 0; i < m_rows.size(); ++i) {
        const AttendanceRow &row = m_rows.at(i);
        m_table->setItem(i, 0, makeItem(row.studentNo));
        m_table->setItem(i, 1, makeItem(row.name));

        auto *combo = new QComboBox(m_table);
        combo->addItems(statusLabels());
        combo->setCurrentIndex(statusIndex(row.status));
        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
            m_dirty = true;
            m_save->setEnabled(true);
            refreshMeta();
        });
        m_table->setCellWidget(i, 2, combo);

        // 备注：用来区分「特殊情况」这类需要说明的记录
        auto *noteEdit = new QLineEdit(m_table);
        noteEdit->setPlaceholderText(QStringLiteral("备注（可留空）"));
        noteEdit->setText(row.note);
        connect(noteEdit, &QLineEdit::textEdited, this, [this]() {
            m_dirty = true;
            m_save->setEnabled(true);
        });
        m_table->setCellWidget(i, 3, noteEdit);
    }
    // 学号/姓名均分剩余宽度，状态列固定宽度，避免单元格里的下拉框被拉成一条长条
    auto *header = m_table->horizontalHeader();
    header->setStretchLastSection(false);
    header->setSectionResizeMode(0, QHeaderView::Stretch);
    header->setSectionResizeMode(1, QHeaderView::Stretch);
    header->setSectionResizeMode(2, QHeaderView::Fixed);
    header->setSectionResizeMode(3, QHeaderView::Stretch);
    m_table->setColumnWidth(2, 200);
    refreshMeta();
}

void AttendancePage::refreshMeta()
{
    int total = m_table->rowCount();
    QMap<QString, int> counts;
    for (int i = 0; i < total; ++i) {
        auto *combo = qobject_cast<QComboBox *>(m_table->cellWidget(i, 2));
        const QString label = combo ? combo->currentText() : QString();
        counts[label] += 1;
    }

    QStringList bits;
    for (const QString &label : statusLabels()) {
        if (counts.value(label) > 0)
            bits.append(QStringLiteral("%1 %2").arg(label).arg(counts.value(label)));
    }
    // 标签已统一为「已到」；出勤率分母剔除请假与特殊情况
    const int present = counts.value(QStringLiteral("已到"));
    const int leaveCount = counts.value(QStringLiteral("请假"));
    const int specialCount = counts.value(QStringLiteral("特殊情况"));
    const int denominator = total - leaveCount - specialCount;
    const double rate = denominator > 0 ? (present * 100.0 / denominator) : 0.0;

    m_meta->setText(QStringLiteral("应到 %1 人 · %2 · 出勤率 %3%%4")
                        .arg(total)
                        .arg(bits.join(QStringLiteral(" · ")))
                        .arg(QString::number(rate, 'f', 1))
                        .arg(m_dirty ? QStringLiteral(" · 有未保存的修改") : QString()));
}

void AttendancePage::onMarkAll(int statusIndexValue)
{
    for (int i = 0; i < m_table->rowCount(); ++i) {
        auto *combo = qobject_cast<QComboBox *>(m_table->cellWidget(i, 2));
        if (!combo)
            continue;
        combo->blockSignals(true);
        combo->setCurrentIndex(statusIndexValue);
        combo->blockSignals(false);
    }
    m_dirty = true;
    m_save->setEnabled(true);
    refreshMeta();
}

void AttendancePage::onSave()
{
    if (!m_repository || m_sessionId <= 0)
        return;
    if (m_rows.isEmpty()) {
        notify(this, QStringLiteral("无法保存"), QStringLiteral("没有可保存的考勤记录"));
        return;
    }

    // 统一走 CheckinService：与控制台「流入考勤」、网页端保存是同一路径，
    // 好处是每次保存都会写 checkin_events（审计/申诉可追溯），并复用状态校验与幂等逻辑。
    IntegrationService integrations(*m_repository);
    CheckinService checkin(*m_repository, integrations);

    const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
    QString error;
    int saved = 0;
    for (int i = 0; i < m_rows.size(); ++i) {
        auto *combo = qobject_cast<QComboBox *>(m_table->cellWidget(i, 2));
        if (!combo)
            continue;
        const AttendanceRow &row = m_rows.at(i);
        const QString status = statusKeys().value(combo->currentIndex());

        checkin::Request request;
        request.channel = checkin::Channel::Manual;
        request.sessionId = m_sessionId;
        request.studentNo = row.studentNo;
        request.status = status;
        request.force = true;   // 控制台是权威操作，不受打卡时间窗限制
        request.idempotencyKey = QStringLiteral("console-att-%1-%2-%3-%4")
                                     .arg(m_sessionId)
                                     .arg(row.studentNo, status)
                                     .arg(stamp);
        QJsonObject evidence;
        evidence.insert(QStringLiteral("source"), QStringLiteral("console"));
        request.evidence = evidence;

        const checkin::Result result =
            checkin.submit(request, QStringLiteral("console"), QStringLiteral("local"));
        if (result.outcome == checkin::Outcome::Rejected) {
            notify(this, QStringLiteral("保存失败"),
                   QStringLiteral("%1：%2").arg(row.name, result.message));
            return;
        }
        ++saved;

        // 备注与状态分开存：状态走服务，备注是展示层附加信息
        auto *noteEdit = qobject_cast<QLineEdit *>(m_table->cellWidget(i, 3));
        if (noteEdit
            && !m_repository->setAttendanceNote(m_sessionId, row.studentId,
                                                noteEdit->text().trimmed(), &error)) {
            notify(this, QStringLiteral("备注保存失败"), error);
            return;
        }
    }

    loadAttendance(m_sessionId);
    notify(this, QStringLiteral("已保存"),
           QStringLiteral("考勤已写入 %1 人，场次统计已自动重算").arg(saved));
}
} // namespace ov::ui
