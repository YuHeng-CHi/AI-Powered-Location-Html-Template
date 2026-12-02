// ============================================================
// ui/dialogs.h
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>
#include <QVector>

class QLineEdit;
class QComboBox;
class QCheckBox;

namespace ov::ui {

/// 通用表单字段：options 非空时渲染成下拉框，password 为密码输入框。
struct FormField
{
    QString key;
    QString label;
    QString value;
    QString placeholder;
    QStringList options;   ///< 非空 → 下拉框（显示值即提交值）
    bool password = false;
    bool readOnly = false;
};

/// 通用表单弹窗：字段由调用方声明，确定后通过 value() 取值。
class FormDialog : public QDialog {
    Q_OBJECT
public:
    FormDialog(const QString &title, const QString &subtitle,
               const QVector<FormField> &fields, QWidget *parent = nullptr);

    QString value(const QString &key) const;
    void setError(const QString &message);

private:
    struct Row {
        FormField field;
        QLineEdit *line = nullptr;
        QComboBox *combo = nullptr;
    };
    QVector<Row> m_rows;
    class QLabel *m_error = nullptr;
};

/// 确认弹窗（危险操作统一走这里）。
bool confirm(QWidget *parent, const QString &title, const QString &text,
             const QString &okText = QStringLiteral("确认"));

/// 提示弹窗。
void notify(QWidget *parent, const QString &title, const QString &text);

} // namespace ov::ui
