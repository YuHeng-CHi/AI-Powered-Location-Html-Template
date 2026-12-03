// ============================================================
// ui/page_common.h
// 职责：Qt 页面：common 标签页
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#pragma once

// ============================================================
// 桌面控制台各页共用的表格/状态工具。
// 抽出来是为了让 page_*.cpp 每个文件只关心自己那一屏的业务。
// ============================================================

#include "domain/models.h"

#include <QString>
#include <QStringList>
#include <QVector>

class QTableWidget;
class QTableWidgetItem;
class QWidget;

namespace ov::ui::page {

/// 五态的中文标签（与签到状态一一对应）。
const QStringList &statusLabels();
const QStringList &statusKeys();
/// 状态 → 下拉框索引。
int statusIndex(const QString &status);

/// 统一表格外观 + 表头。
void prepareTable(QTableWidget *table, const QStringList &headers);
QTableWidgetItem *makeItem(const QString &text, int alignment = Qt::AlignLeft | Qt::AlignVCenter);

/// 读取 CSV 文件（UTF-8）；失败时给出中文原因。
bool readCsvFile(const QString &path, QVector<QStringList> *rows, QString *errorMessage);
/// 在表头里找第一个命中的别名列，找不到返回 -1。
int findColumn(const QStringList &header, const QStringList &aliases);
QString cell(const QStringList &row, int index);

/// 焦点是否落在 root 或其子控件里。
/// 自动刷新据此跳过「用户正在这一屏输入/操作」的情况，避免重建表格打断输入。
bool focusInside(QWidget *root);

} // namespace ov::ui::page
