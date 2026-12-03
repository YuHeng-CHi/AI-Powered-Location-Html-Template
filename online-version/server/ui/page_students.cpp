// ============================================================
// ui/page_students.cpp
// 职责：Qt 页面：students 标签页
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

// 本文件：学生名单页（StudentsPage）
using namespace ov::ui::page;

namespace ov::ui {

namespace {

/// 自动刷新用：两次查询结果是否完全一致（一致就不重建表格，避免闪烁与丢选中）
bool sameRows(const QVector<StudentRow> &left, const QVector<StudentRow> &right)
{
    if (left.size() != right.size())
        return false;
    for (int i = 0; i < left.size(); ++i) {
        if (left.at(i).id != right.at(i).id || left.at(i).studentNo != right.at(i).studentNo
            || left.at(i).name != right.at(i).name)
            return false;
    }
    return true;
}

} // namespace

// ============================================================
// 学生名单
// ============================================================

StudentsPage::StudentsPage(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *toolbar = new QHBoxLayout;
    toolbar->setSpacing(8);
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(QStringLiteral("按姓名或学号搜索…"));
    toolbar->addWidget(m_search, 1);

    auto *searchBtn = new QPushButton(QStringLiteral("搜索"), this);
    auto *resetBtn = new QPushButton(QStringLiteral("重置"), this);
    auto *addBtn = new QPushButton(QStringLiteral("新增"), this);
    addBtn->setObjectName(QStringLiteral("primary"));
    auto *editBtn = new QPushButton(QStringLiteral("编辑"), this);
    auto *deleteBtn = new QPushButton(QStringLiteral("删除"), this);
    deleteBtn->setObjectName(QStringLiteral("danger"));
    auto *importBtn = new QPushButton(QStringLiteral("导入 CSV"), this);
    auto *exportBtn = new QPushButton(QStringLiteral("导出 CSV"), this);
    for (QPushButton *button :
         {searchBtn, resetBtn, addBtn, editBtn, deleteBtn, importBtn, exportBtn}) {
        toolbar->addWidget(button);
    }
    layout->addLayout(toolbar);

    m_table = new QTableWidget(this);
    prepareTable(m_table, {QStringLiteral("学号"), QStringLiteral("姓名")});
    layout->addWidget(m_table, 1);

    m_info = new QLabel(this);
    m_info->setObjectName(QStringLiteral("hint"));
    layout->addWidget(m_info);

    connect(addBtn, &QPushButton::clicked, this, &StudentsPage::onAdd);
    connect(editBtn, &QPushButton::clicked, this, &StudentsPage::onEdit);
    connect(deleteBtn, &QPushButton::clicked, this, &StudentsPage::onDelete);
    connect(importBtn, &QPushButton::clicked, this, &StudentsPage::onImport);
    connect(exportBtn, &QPushButton::clicked, this, &StudentsPage::onExport);
    connect(searchBtn, &QPushButton::clicked, this, &StudentsPage::onSearch);
    connect(m_search, &QLineEdit::returnPressed, this, &StudentsPage::onSearch);
    connect(resetBtn, &QPushButton::clicked, this, [this]() {
        m_search->clear();
        refresh();
    });
    connect(m_table, &QTableWidget::doubleClicked, this, &StudentsPage::onEdit);
}

void StudentsPage::setRepository(Repository *repository)
{
    m_repository = repository;
    m_admin = repository ? std::make_unique<AdminService>(*repository) : nullptr;
    refresh();
}

void StudentsPage::refresh()
{
    reload(false);
}

void StudentsPage::refreshLive()
{
    reload(true);
}

void StudentsPage::reload(bool keepView)
{
    if (!m_repository) {
        m_rows.clear();
        m_table->setRowCount(0);
        m_info->setText(QStringLiteral("数据库未打开"));
        return;
    }

    QVector<StudentRow> fresh;
    QString error;
    if (!m_repository->listStudents(m_search->text(), &fresh, &error)) {
        // 自动刷新失败时保留界面上已有数据，只在手动刷新时提示错误
        if (!keepView)
            m_info->setText(QStringLiteral("读取失败：") + error);
        return;
    }
    if (keepView && sameRows(fresh, m_rows))
        return;   // 没变化就别动表格：保住选中行、滚动位置与正在看的行

    const qint64 keepId = keepView ? selectedId() : 0;
    QScrollBar *bar = m_table->verticalScrollBar();
    const int scroll = keepView ? bar->value() : 0;

    m_rows = fresh;
    m_table->setRowCount(m_rows.size());
    for (int i = 0; i < m_rows.size(); ++i) {
        const StudentRow &row = m_rows.at(i);
        m_table->setItem(i, 0, makeItem(row.studentNo));
        m_table->setItem(i, 1, makeItem(row.name));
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

    m_info->setText(QStringLiteral("共 %1 名学生 · 双击行可编辑").arg(m_rows.size()));
}

qint64 StudentsPage::selectedId() const
{
    const int index = m_table->currentRow();
    if (index < 0 || index >= m_rows.size())
        return 0;
    return m_rows.at(index).id;
}

void StudentsPage::onAdd()
{
    if (!m_repository)
        return;
    FormDialog dialog(QStringLiteral("新增学生"),
                      QStringLiteral("学号唯一，用于考勤明细关联"), {
                          {QStringLiteral("studentNo"), QStringLiteral("学号"), QString(),
                           QStringLiteral("例如 2024010129")},
                          {QStringLiteral("name"), QStringLiteral("姓名"), QString(),
                           QStringLiteral("例如 张三")},
                      }, this);

    while (dialog.exec() == QDialog::Accepted) {
        StudentRow row;
        row.studentNo = dialog.value(QStringLiteral("studentNo")).trimmed();
        row.name = dialog.value(QStringLiteral("name")).trimmed();
        if (row.studentNo.isEmpty() || row.name.isEmpty()) {
            dialog.setError(QStringLiteral("学号和姓名都不能为空"));
            continue;
        }
        QString error;
        qint64 newId = 0;
        if (!m_admin->createStudent(row, &newId, &error)) {
            dialog.setError(error);
            continue;
        }
        refresh();
        return;
    }
}

void StudentsPage::onEdit()
{
    if (!m_repository)
        return;
    const int index = m_table->currentRow();
    if (index < 0 || index >= m_rows.size())
        return;
    StudentRow row = m_rows.at(index);

    FormDialog dialog(QStringLiteral("编辑学生"), QStringLiteral("修改学号或姓名"), {
                          {QStringLiteral("studentNo"), QStringLiteral("学号"), row.studentNo, QString()},
                          {QStringLiteral("name"), QStringLiteral("姓名"), row.name, QString()},
                      }, this);

    while (dialog.exec() == QDialog::Accepted) {
        row.studentNo = dialog.value(QStringLiteral("studentNo")).trimmed();
        row.name = dialog.value(QStringLiteral("name")).trimmed();
        if (row.studentNo.isEmpty() || row.name.isEmpty()) {
            dialog.setError(QStringLiteral("学号和姓名都不能为空"));
            continue;
        }
        QString error;
        if (!m_admin->updateStudent(row, &error)) {
            dialog.setError(error);
            continue;
        }
        refresh();
        return;
    }
}

void StudentsPage::onDelete()
{
    if (!m_repository)
        return;
    const int index = m_table->currentRow();
    if (index < 0 || index >= m_rows.size())
        return;
    const StudentRow row = m_rows.at(index);
    if (!confirm(this, QStringLiteral("删除学生"),
                 QStringLiteral("确定删除「%1」吗？该学生的考勤与座位记录会一并删除，且不可恢复。")
                     .arg(row.name)))
        return;

    QString error;
    if (!m_admin->deleteStudent(row.id, &error)) {
        notify(this, QStringLiteral("删除失败"), error);
        return;
    }
    refresh();
}

void StudentsPage::onSearch() { refresh(); }

void StudentsPage::onImport()
{
    if (!m_repository)
        return;
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("导入学生 CSV"), QString(),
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
    const int noIndex = findColumn(header, {QStringLiteral("学号"), QStringLiteral("studentNo")});
    const int nameIndex = findColumn(header, {QStringLiteral("姓名"), QStringLiteral("name")});
    if (noIndex < 0 || nameIndex < 0) {
        notify(this, QStringLiteral("导入失败"),
               QStringLiteral("CSV 表头需要包含「学号」和「姓名」两列"));
        return;
    }

    QJsonArray rows;
    for (int i = 1; i < records.size(); ++i) {
        const QStringList &record = records.at(i);
        const QString studentNo = cell(record, noIndex);
        const QString name = cell(record, nameIndex);
        if (studentNo.isEmpty() || name.isEmpty())
            continue;
        QJsonObject object;
        object.insert(QStringLiteral("studentNo"), studentNo);
        object.insert(QStringLiteral("name"), name);
        rows.append(object);
    }
    if (rows.isEmpty()) {
        notify(this, QStringLiteral("导入失败"), QStringLiteral("没有有效数据行"));
        return;
    }

    int inserted = 0;
    int updated = 0;
    if (!m_repository->importStudents(rows, &inserted, &updated, &error)) {
        notify(this, QStringLiteral("导入失败"), error);
        return;
    }
    refresh();
    notify(this, QStringLiteral("导入完成"),
           QStringLiteral("新增 %1 条，更新 %2 条").arg(inserted).arg(updated));
}

void StudentsPage::onExport()
{
    if (!m_repository)
        return;
    QVector<StudentRow> rows;
    QString error;
    if (!m_repository->listStudents(QString(), &rows, &error)) {
        notify(this, QStringLiteral("导出失败"), error);
        return;
    }

    QVector<QStringList> csvRows;
    csvRows.reserve(rows.size());
    for (const StudentRow &row : rows)
        csvRows.append({row.studentNo, row.name});

    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出学生名单"), QStringLiteral("学生名单.csv"),
        QStringLiteral("CSV 文件 (*.csv)"));
    if (path.isEmpty())
        return;

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        notify(this, QStringLiteral("导出失败"), QStringLiteral("无法写入：") + path);
        return;
    }
    file.write(buildCsv({QStringLiteral("学号"), QStringLiteral("姓名")}, csvRows));
    file.commit();
    notify(this, QStringLiteral("已导出"),
           QStringLiteral("%1 名学生已写入\n%2").arg(rows.size()).arg(path));
}


} // namespace ov::ui
