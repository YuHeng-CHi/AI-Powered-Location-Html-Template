// ============================================================
// ui/page_sessions.cpp
// 职责：Qt 页面：sessions 标签页
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#include "data_pages.h"
#include "api/csv.h"
#include "page_common.h"

#include "dialogs.h"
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
#include <QScrollBar>
#include <QTableWidget>
#include <QVBoxLayout>

// 本文件：考勤场次页（SessionsPage）
using namespace ov::ui::page;

namespace ov::ui {

namespace {

/// 自动刷新用：场次行（含统计列）是否完全一致
bool sameRows(const QVector<SessionRow> &left, const QVector<SessionRow> &right)
{
    if (left.size() != right.size())
        return false;
    for (int i = 0; i < left.size(); ++i) {
        const SessionRow &a = left.at(i);
        const SessionRow &b = right.at(i);
        if (a.id != b.id || a.date != b.date || a.course != b.course || a.total != b.total
            || a.present != b.present || a.late != b.late || a.early != b.early
            || a.absent != b.absent || a.leave != b.leave || a.special != b.special
            || a.rate != b.rate)
            return false;
    }
    return true;
}

} // namespace

// ============================================================
// 考勤场次
// ============================================================

SessionsPage::SessionsPage(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *toolbar = new QHBoxLayout;
    toolbar->setSpacing(8);
    auto *addBtn = new QPushButton(QStringLiteral("新建场次"), this);
    addBtn->setObjectName(QStringLiteral("primary"));
    auto *editBtn = new QPushButton(QStringLiteral("编辑"), this);
    auto *deleteBtn = new QPushButton(QStringLiteral("删除"), this);
    deleteBtn->setObjectName(QStringLiteral("danger"));
    auto *attBtn = new QPushButton(QStringLiteral("考勤录入"), this);
    auto *importBtn = new QPushButton(QStringLiteral("导入 CSV"), this);
    auto *exportBtn = new QPushButton(QStringLiteral("导出 CSV"), this);
    auto *refreshBtn = new QPushButton(QStringLiteral("刷新"), this);
    for (QPushButton *button :
         {addBtn, editBtn, deleteBtn, attBtn, importBtn, exportBtn, refreshBtn}) {
        toolbar->addWidget(button);
    }
    toolbar->addStretch(1);
    layout->addLayout(toolbar);

    m_table = new QTableWidget(this);
    prepareTable(m_table, {QStringLiteral("日期"), QStringLiteral("课程"), QStringLiteral("应到"),
                           QStringLiteral("实到"), QStringLiteral("迟到"), QStringLiteral("早退"),
                           QStringLiteral("缺勤"), QStringLiteral("请假"), QStringLiteral("特殊情况"),
                           QStringLiteral("出勤率")});
    layout->addWidget(m_table, 1);

    auto *footer = new QHBoxLayout;
    footer->setSpacing(8);
    m_info = new QLabel(this);
    m_info->setObjectName(QStringLiteral("hint"));
    footer->addWidget(m_info, 1);
    auto *prevBtn = new QPushButton(QStringLiteral("上一页"), this);
    auto *nextBtn = new QPushButton(QStringLiteral("下一页"), this);
    footer->addWidget(prevBtn);
    footer->addWidget(nextBtn);
    layout->addLayout(footer);

    connect(addBtn, &QPushButton::clicked, this, &SessionsPage::onAdd);
    connect(editBtn, &QPushButton::clicked, this, &SessionsPage::onEdit);
    connect(deleteBtn, &QPushButton::clicked, this, &SessionsPage::onDelete);
    connect(attBtn, &QPushButton::clicked, this, &SessionsPage::onEnterAttendance);
    connect(importBtn, &QPushButton::clicked, this, &SessionsPage::onImport);
    connect(exportBtn, &QPushButton::clicked, this, &SessionsPage::onExport);
    connect(refreshBtn, &QPushButton::clicked, this, &SessionsPage::refresh);
    connect(prevBtn, &QPushButton::clicked, this, &SessionsPage::onPrevPage);
    connect(nextBtn, &QPushButton::clicked, this, &SessionsPage::onNextPage);
    connect(m_table, &QTableWidget::doubleClicked, this, &SessionsPage::onEnterAttendance);
}

void SessionsPage::setRepository(Repository *repository)
{
    m_repository = repository;
    m_admin = repository ? std::make_unique<AdminService>(*repository) : nullptr;
    m_offset = 0;
    refresh();
}

void SessionsPage::refresh()
{
    reload(false);
}

void SessionsPage::refreshLive()
{
    reload(true);
}

void SessionsPage::reload(bool keepView)
{
    if (!m_repository) {
        m_rows.clear();
        m_table->setRowCount(0);
        m_info->setText(QStringLiteral("数据库未打开"));
        return;
    }

    QVector<SessionRow> fresh;
    int total = 0;
    QString error;
    if (!m_repository->listSessions(m_limit, m_offset, &fresh, &total, &error)) {
        if (!keepView)
            m_info->setText(QStringLiteral("读取失败：") + error);
        return;
    }
    if (keepView && sameRows(fresh, m_rows) && total == m_total)
        return;   // 统计没变化：不重建表格，保住当前页的选中行与滚动位置

    const int keepRow = keepView ? selectedRow() : -1;
    const qint64 keepId = (keepRow >= 0 && keepRow < m_rows.size()) ? m_rows.at(keepRow).id : 0;
    QScrollBar *bar = m_table->verticalScrollBar();
    const int scroll = keepView ? bar->value() : 0;

    m_rows = fresh;
    m_total = total;
    m_table->setRowCount(m_rows.size());
    for (int i = 0; i < m_rows.size(); ++i) {
        const SessionRow &row = m_rows.at(i);
        const int right = Qt::AlignRight | Qt::AlignVCenter;
        m_table->setItem(i, 0, makeItem(row.date));
        m_table->setItem(i, 1, makeItem(row.course));
        m_table->setItem(i, 2, makeItem(QString::number(row.total), right));
        m_table->setItem(i, 3, makeItem(QString::number(row.present), right));
        m_table->setItem(i, 4, makeItem(QString::number(row.late), right));
        m_table->setItem(i, 5, makeItem(QString::number(row.early), right));
        m_table->setItem(i, 6, makeItem(QString::number(row.absent), right));
        m_table->setItem(i, 7, makeItem(QString::number(row.leave), right));
        m_table->setItem(i, 8, makeItem(QString::number(row.special), right));
        m_table->setItem(i, 9, makeItem(QStringLiteral("%1%").arg(row.rate, 0, 'f', 1), right));
    }
    m_table->resizeColumnsToContents();

    if (keepId > 0) {
        for (int i = 0; i < m_rows.size(); ++i) {
            if (m_rows.at(i).id == keepId) {
                m_table->selectRow(i);
                break;
            }
        }
    }
    if (keepView)
        bar->setValue(scroll);

    const int first = m_total == 0 ? 0 : m_offset + 1;
    const int last = m_offset + m_rows.size();
    m_info->setText(QStringLiteral("共 %1 场 · 当前 %2-%3 · 双击行进入考勤录入")
                        .arg(m_total)
                        .arg(first)
                        .arg(last));
}

int SessionsPage::selectedRow() const
{
    return m_table->currentRow();
}

void SessionsPage::onAdd()
{
    if (!m_repository)
        return;

    const QString today = QDate::currentDate().toString(Qt::ISODate);
    // 默认初始状态由设置决定：present=默认全勤（手动点名），absent=全部未到（按签到回填）
    const QString seedStatus = m_repository->setting(QStringLiteral("session.defaultStatus"),
                                                      QStringLiteral("present"));
    const QString hint = seedStatus == QLatin1String("absent")
        ? QStringLiteral("新场次将把全班记为「未到」，之后由签到/表单回填")
        : QStringLiteral("新建后按当前名单默认全勤，随后到「考勤录入」逐人调整");
    FormDialog dialog(QStringLiteral("新建场次"), hint, {
                          {QStringLiteral("date"), QStringLiteral("日期"), today,
                           QStringLiteral("yyyy-MM-dd")},
                          {QStringLiteral("course"), QStringLiteral("课程"), QString(),
                           QStringLiteral("例如 线性代数")},
                          {QStringLiteral("avgTime"), QStringLiteral("签到时间说明"), QString(),
                           QStringLiteral("例如 07:52")},
                      }, this);

    while (dialog.exec() == QDialog::Accepted) {
        SessionRow created;
        QString error;
        if (!m_admin->createSession(dialog.value(QStringLiteral("date")),
                                         dialog.value(QStringLiteral("course")),
                                         dialog.value(QStringLiteral("avgTime")), seedStatus,
                                         &created, &error)) {
            dialog.setError(error);
            continue;
        }
        refresh();
        return;
    }
}

void SessionsPage::onEdit()
{
    if (!m_repository)
        return;
    const int index = selectedRow();
    if (index < 0 || index >= m_rows.size())
        return;
    SessionRow row = m_rows.at(index);

    FormDialog dialog(QStringLiteral("编辑场次"),
                      QStringLiteral("统计数字由考勤明细自动计算，这里只改日期、课程与说明"), {
                          {QStringLiteral("date"), QStringLiteral("日期"), row.date, QStringLiteral("yyyy-MM-dd")},
                          {QStringLiteral("course"), QStringLiteral("课程"), row.course, QString()},
                          {QStringLiteral("avgTime"), QStringLiteral("签到时间说明"), row.avgTime, QString()},
                          {QStringLiteral("realtime"), QStringLiteral("实时接龙"), row.realtime
                               ? QStringLiteral("是") : QStringLiteral("否"),
                           QString(), {QStringLiteral("否"), QStringLiteral("是")}},
                      }, this);

    while (dialog.exec() == QDialog::Accepted) {
        row.date = dialog.value(QStringLiteral("date")).trimmed();
        row.course = dialog.value(QStringLiteral("course")).trimmed();
        row.avgTime = dialog.value(QStringLiteral("avgTime")).trimmed();
        row.realtime = dialog.value(QStringLiteral("realtime")) == QStringLiteral("是");
        QString error;
        if (!m_admin->updateSession(row, &error)) {
            dialog.setError(error);
            continue;
        }
        refresh();
        return;
    }
}

void SessionsPage::onDelete()
{
    if (!m_repository)
        return;
    const int index = selectedRow();
    if (index < 0 || index >= m_rows.size())
        return;
    const SessionRow row = m_rows.at(index);
    if (!confirm(this, QStringLiteral("删除场次"),
                 QStringLiteral("确定删除 %1 %2 这场签到吗？该场考勤明细与座位会一并删除。")
                     .arg(row.date, row.course)))
        return;

    QString error;
    if (!m_admin->deleteSession(row.id, &error)) {
        notify(this, QStringLiteral("删除失败"), error);
        return;
    }
    refresh();
}

void SessionsPage::onEnterAttendance()
{
    const int index = selectedRow();
    if (index < 0 || index >= m_rows.size())
        return;
    emit attendanceRequested(m_rows.at(index).id);
}

void SessionsPage::onPrevPage()
{
    m_offset = qMax(0, m_offset - m_limit);
    refresh();
}

void SessionsPage::onNextPage()
{
    if (m_offset + m_limit >= m_total)
        return;
    m_offset += m_limit;
    refresh();
}

void SessionsPage::onImport()
{
    if (!m_repository)
        return;
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("导入场次 CSV"), QString(),
        QStringLiteral("CSV 文件 (*.csv *.txt);;所有文件 (*)"));
    if (path.isEmpty())
        return;

    QVector<QStringList> records;
    QString error;
    if (!readCsvFile(path, &records, &error)) {
        notify(this, QStringLiteral("导入失败"), error);
        return;
    }

    const QStringList header = records.first();
    const int dateIndex = findColumn(header, {QStringLiteral("日期"), QStringLiteral("date")});
    const int courseIndex = findColumn(header, {QStringLiteral("课程"), QStringLiteral("course")});
    if (dateIndex < 0 || courseIndex < 0) {
        notify(this, QStringLiteral("导入失败"),
               QStringLiteral("CSV 表头需要包含「日期」和「课程」两列"));
        return;
    }
    const int totalIndex = findColumn(header, {QStringLiteral("应到"), QStringLiteral("total")});
    const int presentIndex = findColumn(header, {QStringLiteral("实到"), QStringLiteral("present")});
    const int lateIndex = findColumn(header, {QStringLiteral("迟到"), QStringLiteral("late")});
    const int earlyIndex = findColumn(header, {QStringLiteral("早退"), QStringLiteral("early")});
    const int absentIndex = findColumn(header, {QStringLiteral("缺勤"), QStringLiteral("absent")});
    const int leaveIndex = findColumn(header, {QStringLiteral("请假"), QStringLiteral("leave")});
    const int timeIndex = findColumn(header, {QStringLiteral("平均时间"), QStringLiteral("签到时间"),
                                              QStringLiteral("avgTime")});

    QJsonArray rows;
    for (int i = 1; i < records.size(); ++i) {
        const QStringList &record = records.at(i);
        const QString date = cell(record, dateIndex);
        const QString course = cell(record, courseIndex);
        if (date.isEmpty() || course.isEmpty())
            continue;
        QJsonObject object;
        object.insert(QStringLiteral("date"), date);
        object.insert(QStringLiteral("course"), course);
        object.insert(QStringLiteral("present"), cell(record, presentIndex).toInt());
        object.insert(QStringLiteral("late"), cell(record, lateIndex).toInt());
        object.insert(QStringLiteral("early"), cell(record, earlyIndex).toInt());
        object.insert(QStringLiteral("absent"), cell(record, absentIndex).toInt());
        object.insert(QStringLiteral("leave"), cell(record, leaveIndex).toInt());
        const int total = cell(record, totalIndex).toInt();
        if (total > 0)
            object.insert(QStringLiteral("total"), total);
        object.insert(QStringLiteral("avgTime"), cell(record, timeIndex));
        rows.append(object);
    }
    if (rows.isEmpty()) {
        notify(this, QStringLiteral("导入失败"), QStringLiteral("没有有效数据行"));
        return;
    }

    int inserted = 0;
    int updated = 0;
    if (!m_repository->importSessions(rows, &inserted, &updated, &error)) {
        notify(this, QStringLiteral("导入失败"), error);
        return;
    }
    refresh();
    notify(this, QStringLiteral("导入完成"),
           QStringLiteral("新增 %1 场，更新 %2 场").arg(inserted).arg(updated));
}

void SessionsPage::onExport()
{
    if (!m_repository)
        return;
    QVector<SessionRow> rows;
    int total = 0;
    QString error;
    if (!m_repository->listSessions(100000, 0, &rows, &total, &error)) {
        notify(this, QStringLiteral("导出失败"), error);
        return;
    }

    QVector<QStringList> csvRows;
    csvRows.reserve(rows.size());
    for (const SessionRow &row : rows) {
        csvRows.append({row.date,
                        row.course,
                        QString::number(row.total),
                        QString::number(row.present),
                        QString::number(row.late),
                        QString::number(row.early),
                        QString::number(row.absent),
                        QString::number(row.leave),
                        QString::number(row.special),
                        QString::number(row.rate, 'f', 1),
                        row.avgTime});
    }

    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出场次"), QStringLiteral("考勤场次.csv"),
        QStringLiteral("CSV 文件 (*.csv)"));
    if (path.isEmpty())
        return;

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        notify(this, QStringLiteral("导出失败"), QStringLiteral("无法写入：") + path);
        return;
    }
    file.write(buildCsv({QStringLiteral("日期"), QStringLiteral("课程"), QStringLiteral("应到"),
                         QStringLiteral("实到"), QStringLiteral("迟到"), QStringLiteral("早退"),
                         QStringLiteral("缺勤"), QStringLiteral("请假"), QStringLiteral("特殊情况"),
                         QStringLiteral("出勤率(%)"), QStringLiteral("签到时间")},
                        csvRows));
    file.commit();
    notify(this, QStringLiteral("已导出"),
           QStringLiteral("%1 场已写入\n%2").arg(rows.size()).arg(path));
}


} // namespace ov::ui
