// ============================================================
// api/csv.h
// 职责：HTTP 接口层：解析请求、鉴权、调用 service、序列化响应（协议 v2：{ok,data,error}）
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace ov {

/// 单字段转义（含逗号/引号/换行时用双引号包裹）。
QString escapeCsvField(const QString &value);

/// 生成 CSV（UTF-8 BOM + CRLF，Excel 双击可直接打开不乱码）。
QByteArray buildCsv(const QStringList &headers, const QVector<QStringList> &rows);

/// 解析 CSV 文本：支持双引号包裹、字段内逗号/换行、"" 转义；自动跳过 BOM。
bool parseCsv(const QString &text, QVector<QStringList> *rows, QString *errorMessage);

/// 把一行 CSV 的字段按表头映射成 JSON 对象（表头缺失的字段不写入）。
class CsvHeaderMap
{
public:
    explicit CsvHeaderMap(const QStringList &headers) : m_headers(headers) {}
    int indexOf(const QString &name) const { return m_headers.indexOf(name); }
    int indexOfAny(const QStringList &names) const;
    QString value(const QStringList &row, int index) const
    {
        return (index >= 0 && index < row.size()) ? row.at(index).trimmed() : QString();
    }

private:
    QStringList m_headers;
};

} // namespace ov
