// ============================================================
// ui/page_common.cpp
// 职责：Qt 页面：common 标签页
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#include "page_common.h"

#include <QApplication>
#include <QFile>
#include <QHeaderView>
#include <QTableWidget>
#include <QVBoxLayout>

#include "api/csv.h"

namespace ov::ui::page {

const QStringList &statusKeys()
{
    // 与 WPS 签到表单一致：只有 已到 / 请假 / 特殊情况 / 缺勤
    // （历史数据里的 late/early 仍按原标签显示，只是不再提供选择）
    static const QStringList keys = {
        QStringLiteral("present"), QStringLiteral("leave"),
        QStringLiteral("special"), QStringLiteral("absent"),
    };
    return keys;
}

const QStringList &statusLabels()
{
    static const QStringList labels = {
        QStringLiteral("已到"), QStringLiteral("请假"),
        QStringLiteral("特殊情况"), QStringLiteral("缺勤"),
    };
    return labels;
}

int statusIndex(const QString &status)
{
    const int index = statusKeys().indexOf(status);
    return index < 0 ? statusKeys().indexOf(QStringLiteral("absent")) : index;
}

QString statusLabel(const QString &status)
{
    const int index = statusKeys().indexOf(status);
    return index < 0 ? status : statusLabels().at(index);
}

void prepareTable(QTableWidget *table, const QStringList &headers)
{
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setAlternatingRowColors(true);
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultSectionSize(28);
    table->horizontalHeader()->setHighlightSections(false);
    table->horizontalHeader()->setStretchLastSection(true);
}

QTableWidgetItem *makeItem(const QString &text, int alignment)
{
    auto *item = new QTableWidgetItem(text);
    item->setTextAlignment(alignment);
    return item;
}

/// 读取 CSV 文件（UTF-8）；返回 false 时 errorMessage 给出原因。
bool readCsvFile(const QString &path, QVector<QStringList> *rows, QString *errorMessage)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorMessage)
            *errorMessage = QStringLiteral("无法读取文件：") + path;
        return false;
    }
    const QString text = QString::fromUtf8(file.readAll());
    QString parseError;
    if (!parseCsv(text, rows, &parseError)) {
        if (errorMessage)
            *errorMessage = parseError;
        return false;
    }
    if (rows->size() < 2) {
        if (errorMessage)
            *errorMessage = QStringLiteral("CSV 至少需要一行表头和一行数据");
        return false;
    }
    return true;
}

int findColumn(const QStringList &header, const QStringList &aliases)
{
    for (const QString &alias : aliases) {
        const int index = header.indexOf(alias);
        if (index >= 0)
            return index;
    }
    return -1;
}

bool focusInside(QWidget *root)
{
    if (!root)
        return false;
    for (QWidget *widget = QApplication::focusWidget(); widget; widget = widget->parentWidget()) {
        if (widget == root)
            return true;
    }
    return false;
}

QString cell(const QStringList &row, int index)
{
    return (index >= 0 && index < row.size()) ? row.at(index).trimmed() : QString();
}

} // namespace ov::ui::page
