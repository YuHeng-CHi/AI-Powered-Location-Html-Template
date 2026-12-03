// ============================================================
// ui/database_browser.cpp
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#include "database_browser.h"

#include "api/csv.h"
#include "db/repository.h"
#include "dialogs.h"
#include "theme.h"

#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonValue>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollBar>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cmath>

namespace ov::ui {

namespace {

QString cellText(const QJsonValue &value)
{
    if (value.isNull() || value.isUndefined())
        return QStringLiteral("—");
    if (value.isBool())
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (value.isDouble()) {
        const double number = value.toDouble();
        if (qFuzzyCompare(number, std::floor(number)))
            return QString::number(static_cast<qint64>(number));
        return QString::number(number, 'g', 10);
    }
    return value.toString();
}

void prepareTable(QTableWidget *table)
{
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultSectionSize(26);
    table->horizontalHeader()->setHighlightSections(false);
    table->setWordWrap(false);
}

} // namespace

DatabaseBrowser::DatabaseBrowser(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto *top = new QHBoxLayout;
    top->setSpacing(8);
    m_dbInfo = new QLabel(this);
    m_dbInfo->setObjectName(QStringLiteral("hint"));
    top->addWidget(m_dbInfo, 1);

    auto *refreshBtn = new QPushButton(QStringLiteral("刷新表清单"), this);
    auto *exportBtn = new QPushButton(QStringLiteral("导出当前表 CSV"), this);
    top->addWidget(refreshBtn);
    top->addWidget(exportBtn);
    layout->addLayout(top);

    auto *splitter = new QSplitter(Qt::Horizontal, this);

    auto *left = new QWidget(splitter);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(6);
    auto *tablesTitle = new QLabel(QStringLiteral("数据表"), left);
    tablesTitle->setObjectName(QStringLiteral("sectionTitle"));
    leftLayout->addWidget(tablesTitle);
    m_tables = new QListWidget(left);
    m_tables->setMinimumWidth(180);
    m_tables->setMaximumWidth(260);
    leftLayout->addWidget(m_tables, 1);
    splitter->addWidget(left);

    auto *right = new QWidget(splitter);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(6);
    m_schema = new QLabel(right);
    m_schema->setObjectName(QStringLiteral("hint"));
    m_schema->setWordWrap(true);
    rightLayout->addWidget(m_schema);

    m_rows = new QTableWidget(right);
    prepareTable(m_rows);
    rightLayout->addWidget(m_rows, 1);

    auto *pager = new QHBoxLayout;
    pager->setSpacing(8);
    m_pageInfo = new QLabel(right);
    m_pageInfo->setObjectName(QStringLiteral("hint"));
    pager->addWidget(m_pageInfo, 1);
    m_prev = new QPushButton(QStringLiteral("上一页"), right);
    m_next = new QPushButton(QStringLiteral("下一页"), right);
    pager->addWidget(m_prev);
    pager->addWidget(m_next);
    rightLayout->addLayout(pager);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({220, 900});
    layout->addWidget(splitter, 3);

    auto *sqlTitle = new QLabel(QStringLiteral("只读 SQL 查询（SELECT / WITH / PRAGMA / EXPLAIN）"), this);
    sqlTitle->setObjectName(QStringLiteral("sectionTitle"));
    layout->addWidget(sqlTitle);

    auto *sqlRow = new QHBoxLayout;
    sqlRow->setSpacing(8);
    m_sql = new QPlainTextEdit(this);
    m_sql->setPlainText(QStringLiteral(
        "SELECT s.name, a.status, COUNT(*) AS cnt "
        "FROM attendance_records a JOIN students s ON s.id = a.student_id "
        "GROUP BY s.name, a.status ORDER BY cnt DESC LIMIT 50"));
    QFont mono(monoFontFamily());
    mono.setPointSizeF(9.5);
    m_sql->setFont(mono);
    m_sql->setMaximumHeight(96);
    sqlRow->addWidget(m_sql, 1);
    auto *runBtn = new QPushButton(QStringLiteral("执行查询"), this);
    runBtn->setObjectName(QStringLiteral("primary"));
    sqlRow->addWidget(runBtn);
    layout->addLayout(sqlRow);

    m_sqlResult = new QTableWidget(this);
    prepareTable(m_sqlResult);
    layout->addWidget(m_sqlResult, 2);

    m_sqlInfo = new QLabel(this);
    m_sqlInfo->setObjectName(QStringLiteral("hint"));
    layout->addWidget(m_sqlInfo);

    connect(refreshBtn, &QPushButton::clicked, this, &DatabaseBrowser::refresh);
    connect(exportBtn, &QPushButton::clicked, this, &DatabaseBrowser::onExportTable);
    connect(m_tables, &QListWidget::currentRowChanged, this, &DatabaseBrowser::onTableChanged);
    connect(m_prev, &QPushButton::clicked, this, &DatabaseBrowser::onPrevPage);
    connect(m_next, &QPushButton::clicked, this, &DatabaseBrowser::onNextPage);
    connect(runBtn, &QPushButton::clicked, this, &DatabaseBrowser::onRunQuery);
}

void DatabaseBrowser::setRepository(Repository *repository)
{
    m_repository = repository;
    m_currentTable.clear();
    m_offset = 0;
    refresh();
}

void DatabaseBrowser::refresh()
{
    m_tables->blockSignals(true);
    m_tables->clear();
    m_rows->clear();
    m_rows->setRowCount(0);
    m_rows->setColumnCount(0);
    m_schema->clear();
    m_pageInfo->clear();
    m_tables->blockSignals(false);
    m_cachedTable.clear();
    m_cachedOffset = -1;
    m_cachedRows = QJsonArray();

    if (!m_repository) {
        m_dbInfo->setText(QStringLiteral("数据库未打开"));
        return;
    }

    QString error;
    const QStringList names = m_repository->tableNames(&error);
    if (names.isEmpty()) {
        m_dbInfo->setText(error.isEmpty() ? QStringLiteral("没有数据表")
                                          : QStringLiteral("读取表清单失败：") + error);
        return;
    }

    for (const QString &name : names) {
        qint64 count = 0;
        m_repository->tableRows(name, 1, 0, nullptr, &count, nullptr);
        auto *item = new QListWidgetItem(QStringLiteral("%1  (%2)").arg(name).arg(count));
        item->setData(Qt::UserRole, name);
        m_tables->addItem(item);
    }

    const int rows = m_repository->overview().value(QStringLiteral("students")).toInt();
    m_dbInfo->setText(QStringLiteral("共 %1 张表 · 学生 %2 人").arg(names.size()).arg(rows));

    if (!m_currentTable.isEmpty()) {
        setCurrentTable(m_currentTable);
        return;
    }
    m_tables->setCurrentRow(0);
}

void DatabaseBrowser::refreshLive()
{
    if (!m_repository)
        return;

    // 表清单与行数：只有真的变了才重建左侧列表（重建会丢选中项与滚动）
    QString error;
    const QStringList names = m_repository->tableNames(&error);
    if (names.isEmpty())
        return;

    bool same = names.size() == m_tables->count();
    for (int i = 0; same && i < names.size(); ++i) {
        qint64 count = 0;
        m_repository->tableRows(names.at(i), 1, 0, nullptr, &count, nullptr);
        const QListWidgetItem *item = m_tables->item(i);
        same = item
            && item->text() == QStringLiteral("%1  (%2)").arg(names.at(i)).arg(count)
            && item->data(Qt::UserRole).toString() == names.at(i);
    }
    if (!same) {
        // 结构变了（建表/删表/行数变化）：走全量刷新，仍然保留当前查看的表
        refresh();
        return;
    }

    if (m_currentTable.isEmpty())
        return;
    loadTable(m_currentTable);
}

bool DatabaseBrowser::setCurrentTable(const QString &name)
{
    if (!m_repository)
        return false;
    for (int i = 0; i < m_tables->count(); ++i) {
        if (m_tables->item(i)->data(Qt::UserRole).toString() == name) {
            m_tables->setCurrentRow(i);
            return true;
        }
    }
    return false;
}

void DatabaseBrowser::onTableChanged()
{
    QListWidgetItem *item = m_tables->currentItem();
    if (!item)
        return;
    m_currentTable = item->data(Qt::UserRole).toString();
    m_offset = 0;
    loadTable(m_currentTable);
}

void DatabaseBrowser::loadTable(const QString &name)
{
    if (!m_repository)
        return;

    QString error;
    QJsonArray columns;
    if (!m_repository->tableSchema(name, &columns, &error)) {
        m_schema->setText(error);
        return;
    }

    QStringList chips;
    chips.reserve(columns.size());
    for (const QJsonValue &value : columns) {
        const QJsonObject column = value.toObject();
        QString chip = QStringLiteral("<b>%1</b> %2")
                           .arg(column.value(QStringLiteral("name")).toString().toHtmlEscaped(),
                                column.value(QStringLiteral("type")).toString().toHtmlEscaped());
        if (column.value(QStringLiteral("primaryKey")).toBool())
            chip += QStringLiteral(" <span style='color:#d98a1f'>PK</span>");
        chips.append(QStringLiteral("<span style='background:#f1f6fa;border:1px solid %1;"
                                    "border-radius:8px;padding:1px 6px;'>%2</span>")
                         .arg(QString::fromLatin1(theme::kLine), chip));
    }
    const QString chipsText = chips.join(QStringLiteral("&nbsp; "));
    if (m_schema->text() != chipsText)
        m_schema->setText(chipsText);

    QJsonArray rows;
    qint64 total = 0;
    if (!m_repository->tableRows(name, m_limit, m_offset, &rows, &total, &error)) {
        m_pageInfo->setText(error);
        return;
    }
    m_total = total;
    // 自动刷新每 3 秒来一次：数据没变就只更新页码，表格完全不动（滚动/选中都不跳）
    if (name == m_cachedTable && m_offset == m_cachedOffset && rows == m_cachedRows) {
        updatePageLabel();
        return;
    }
    m_cachedTable = name;
    m_cachedOffset = m_offset;
    m_cachedRows = rows;
    fillTable(m_rows, columns, rows);
    updatePageLabel();
}

void DatabaseBrowser::fillTable(QTableWidget *table, const QJsonArray &columns,
                                const QJsonArray &rows)
{
    QStringList headers;
    for (const QJsonValue &value : columns)
        headers.append(value.toObject().value(QStringLiteral("name")).toString());

    // 自动刷新会反复进来：先记住滚动位置与当前格，重建完再放回去，
    // 否则每 3 秒会被弹回第一行。
    QScrollBar *bar = table->verticalScrollBar();
    const int scroll = bar->value();
    const int keepRow = table->currentRow();
    const int keepColumn = table->currentColumn();

    table->clear();
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->setRowCount(rows.size());

    for (int r = 0; r < rows.size(); ++r) {
        const QJsonObject row = rows.at(r).toObject();
        for (int c = 0; c < headers.size(); ++c) {
            auto *item = new QTableWidgetItem(cellText(row.value(headers.at(c))));
            item->setToolTip(item->text());
            table->setItem(r, c, item);
        }
    }
    table->resizeColumnsToContents();
    for (int c = 0; c < headers.size(); ++c) {
        if (table->columnWidth(c) > 320)
            table->setColumnWidth(c, 320);
    }

    if (keepRow >= 0 && keepRow < table->rowCount()) {
        const int maxColumn = qMax(0, static_cast<int>(headers.size()) - 1);
        table->setCurrentCell(keepRow, qBound(0, keepColumn, maxColumn));
    }
    bar->setValue(scroll);
}

void DatabaseBrowser::updatePageLabel()
{
    if (m_total <= 0) {
        m_pageInfo->setText(QStringLiteral("%1 · 没有数据").arg(m_currentTable));
    } else {
        m_pageInfo->setText(QStringLiteral("%1 · 共 %2 行 · 当前 %3-%4")
                                .arg(m_currentTable)
                                .arg(m_total)
                                .arg(m_offset + 1)
                                .arg(qMin<qint64>(m_offset + m_limit, m_total)));
    }
    m_prev->setEnabled(m_offset > 0);
    m_next->setEnabled(m_offset + m_limit < m_total);
}

void DatabaseBrowser::onRefreshRows()
{
    if (!m_repository || m_currentTable.isEmpty())
        return;
    loadTable(m_currentTable);
}

void DatabaseBrowser::onPrevPage()
{
    m_offset = qMax(0, m_offset - m_limit);
    onRefreshRows();
}

void DatabaseBrowser::onNextPage()
{
    if (m_offset + m_limit >= m_total)
        return;
    m_offset += m_limit;
    onRefreshRows();
}

void DatabaseBrowser::onRunQuery()
{
    if (!m_repository) {
        m_sqlInfo->setText(QStringLiteral("数据库未打开"));
        return;
    }
    const QString sql = m_sql->toPlainText().trimmed();
    if (sql.isEmpty()) {
        m_sqlInfo->setText(QStringLiteral("请输入 SQL"));
        return;
    }

    QJsonObject result;
    QString error;
    if (!m_repository->runReadOnlyQuery(sql, 500, &result, &error)) {
        m_sqlInfo->setText(error);
        m_sqlResult->clear();
        m_sqlResult->setRowCount(0);
        m_sqlResult->setColumnCount(0);
        return;
    }

    QJsonArray columns;
    for (const QJsonValue &name : result.value(QStringLiteral("columns")).toArray()) {
        QJsonObject column;
        column.insert(QStringLiteral("name"), name.toString());
        columns.append(column);
    }
    fillTable(m_sqlResult, columns, result.value(QStringLiteral("rows")).toArray());
    m_sqlInfo->setText(QStringLiteral("返回 %1 行%2")
                           .arg(result.value(QStringLiteral("returned")).toInt())
                           .arg(result.value(QStringLiteral("truncated")).toBool()
                                    ? QStringLiteral("（已截断到 500 行）")
                                    : QString()));
}

void DatabaseBrowser::onExportTable()
{
    if (!m_repository || m_currentTable.isEmpty()) {
        notify(this, QStringLiteral("无法导出"), QStringLiteral("请先选择一张数据表"));
        return;
    }

    QJsonArray columns;
    QJsonArray rows;
    qint64 total = 0;
    QString error;
    if (!m_repository->tableSchema(m_currentTable, &columns, &error)
        || !m_repository->tableRows(m_currentTable, 100000, 0, &rows, &total, &error)) {
        notify(this, QStringLiteral("导出失败"), error);
        return;
    }

    QStringList headers;
    for (const QJsonValue &value : columns)
        headers.append(value.toObject().value(QStringLiteral("name")).toString());

    QVector<QStringList> csvRows;
    csvRows.reserve(rows.size());
    for (const QJsonValue &value : rows) {
        const QJsonObject row = value.toObject();
        QStringList cells;
        cells.reserve(headers.size());
        for (const QString &header : headers)
            cells.append(cellText(row.value(header)));
        csvRows.append(cells);
    }

    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出数据表"),
        QStringLiteral("%1.csv").arg(m_currentTable),
        QStringLiteral("CSV 文件 (*.csv)"));
    if (path.isEmpty())
        return;

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        notify(this, QStringLiteral("导出失败"), QStringLiteral("无法写入：") + path);
        return;
    }
    file.write(buildCsv(headers, csvRows));
    file.commit();
    notify(this, QStringLiteral("已导出"),
           QStringLiteral("%1 行已写入\n%2").arg(rows.size()).arg(path));
}

} // namespace ov::ui
