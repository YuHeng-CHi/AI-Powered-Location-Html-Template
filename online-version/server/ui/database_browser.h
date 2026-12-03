// ============================================================
// ui/database_browser.h
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QWidget>

class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace ov {
class Repository;
}

namespace ov::ui {

/// 可视化数据库：左侧表清单，右上实时数据行（分页），右下只读 SQL 控制台。
class DatabaseBrowser : public QWidget {
    Q_OBJECT
public:
    explicit DatabaseBrowser(QWidget *parent = nullptr);

    /// repository 为空表示数据库未打开（界面显示占位提示）。
    void setRepository(Repository *repository);
    void refresh();
    /// 自动刷新：表结构/行数没变就只重载当前页数据，保留分页位置、滚动与选中格
    void refreshLive();
    bool setCurrentTable(const QString &name);

private slots:
    void onTableChanged();
    void onRefreshRows();
    void onPrevPage();
    void onNextPage();
    void onRunQuery();
    void onExportTable();

private:
    void loadTable(const QString &name);
    void fillTable(QTableWidget *table, const QJsonArray &columns, const QJsonArray &rows);
    void updatePageLabel();

    Repository *m_repository = nullptr;
    QListWidget *m_tables = nullptr;
    QLabel *m_dbInfo = nullptr;
    QLabel *m_schema = nullptr;
    QLabel *m_pageInfo = nullptr;
    QTableWidget *m_rows = nullptr;
    QPlainTextEdit *m_sql = nullptr;
    QTableWidget *m_sqlResult = nullptr;
    QLabel *m_sqlInfo = nullptr;
    QPushButton *m_prev = nullptr;
    QPushButton *m_next = nullptr;
    QString m_currentTable;
    int m_limit = 100;
    int m_offset = 0;
    qint64 m_total = 0;
    /// 自动刷新缓存：同一张表、同一页、数据没变就不重排表格
    QString m_cachedTable;
    int m_cachedOffset = -1;
    QJsonArray m_cachedRows;
};

} // namespace ov::ui
