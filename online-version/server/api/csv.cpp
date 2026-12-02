// ============================================================
// api/csv.cpp
// 职责：HTTP 接口层：解析请求、鉴权、调用 service、序列化响应（协议 v2：{ok,data,error}）
// 约定：响应统一走 api::ok / api::fail（{ok,data,error}）；管理端接口需 requireAdmin
// ============================================================
#include "csv.h"

namespace ov {

QString escapeCsvField(const QString &value)
{
    if (value.contains(QLatin1Char(',')) || value.contains(QLatin1Char('"'))
        || value.contains(QLatin1Char('\n')) || value.contains(QLatin1Char('\r'))) {
        QString escaped = value;
        escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        return QLatin1Char('"') + escaped + QLatin1Char('"');
    }
    return value;
}

QByteArray buildCsv(const QStringList &headers, const QVector<QStringList> &rows)
{
    QString text;
    text.reserve(64 * 1024);

    QStringList headerLine;
    headerLine.reserve(headers.size());
    for (const QString &header : headers)
        headerLine.append(escapeCsvField(header));
    text += headerLine.join(QLatin1Char(','));

    for (const QStringList &row : rows) {
        text += QStringLiteral("\r\n");
        QStringList line;
        line.reserve(row.size());
        for (const QString &cell : row)
            line.append(escapeCsvField(cell));
        text += line.join(QLatin1Char(','));
    }
    text += QStringLiteral("\r\n");

    QByteArray bytes = text.toUtf8();
    QByteArray withBom;
    withBom.reserve(bytes.size() + 3);
    withBom += "\xEF\xBB\xBF";
    withBom += bytes;
    return withBom;
}

bool parseCsv(const QString &text, QVector<QStringList> *rows, QString *errorMessage)
{
    QString source = text;
    if (source.startsWith(QChar(0xFEFF)))
        source.remove(0, 1);

    QVector<QStringList> result;
    QStringList current;
    QString field;
    bool inQuotes = false;
    bool fieldStarted = false;

    const auto endField = [&]() {
        current.append(field);
        field.clear();
        fieldStarted = false;
    };
    const auto endRecord = [&]() {
        endField();
        // 丢弃完全空白的行（Excel 常在末尾留空行）
        bool blank = current.size() == 1 && current.first().trimmed().isEmpty();
        if (!blank)
            result.append(current);
        current.clear();
    };

    for (qsizetype i = 0; i < source.size(); ++i) {
        const QChar ch = source.at(i);
        if (inQuotes) {
            if (ch == QLatin1Char('"')) {
                if (i + 1 < source.size() && source.at(i + 1) == QLatin1Char('"')) {
                    field.append(QLatin1Char('"'));
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                field.append(ch);
            }
            continue;
        }
        if (ch == QLatin1Char('"') && !fieldStarted) {
            inQuotes = true;
            fieldStarted = true;
            continue;
        }
        if (ch == QLatin1Char(',')) {
            endField();
            continue;
        }
        if (ch == QLatin1Char('\n')) {
            endRecord();
            continue;
        }
        if (ch == QLatin1Char('\r')) {
            if (i + 1 < source.size() && source.at(i + 1) == QLatin1Char('\n'))
                ++i;
            endRecord();
            continue;
        }
        field.append(ch);
        fieldStarted = true;
    }

    if (inQuotes) {
        if (errorMessage)
            *errorMessage = QStringLiteral("CSV 引号未闭合");
        return false;
    }
    if (!field.isEmpty() || !current.isEmpty())
        endRecord();

    if (rows)
        *rows = result;
    return true;
}

int CsvHeaderMap::indexOfAny(const QStringList &names) const
{
    for (const QString &name : names) {
        const int index = m_headers.indexOf(name);
        if (index >= 0)
            return index;
    }
    return -1;
}

} // namespace ov
