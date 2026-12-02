// ============================================================
// ui/dialogs.cpp
// 职责：Qt 桌面控制台：页面与主窗口装配（不直接处理 HTTP）
// 约定：桌面端直接调用 Repository/Service，不经过 HTTP 接口
// ============================================================
#include "dialogs.h"

#include "theme.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace ov::ui {

FormDialog::FormDialog(const QString &title, const QString &subtitle,
                       const QVector<FormField> &fields, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(title);
    setModal(true);
    setMinimumWidth(430);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(10);

    auto *titleLabel = new QLabel(title, this);
    titleLabel->setStyleSheet(QStringLiteral("font-size:16px;font-weight:800;"));
    layout->addWidget(titleLabel);

    if (!subtitle.isEmpty()) {
        auto *subLabel = new QLabel(subtitle, this);
        subLabel->setWordWrap(true);
        subLabel->setStyleSheet(QStringLiteral("color:%1;font-size:12px;")
                                    .arg(QString::fromLatin1(theme::kInk2)));
        layout->addWidget(subLabel);
    }

    auto *form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(10);

    for (const FormField &field : fields) {
        Row row;
        row.field = field;
        if (!field.options.isEmpty()) {
            row.combo = new QComboBox(this);
            row.combo->addItems(field.options);
            row.combo->setCurrentText(field.value);
            row.combo->setEnabled(!field.readOnly);
            form->addRow(field.label, row.combo);
        } else {
            row.line = new QLineEdit(field.value, this);
            row.line->setPlaceholderText(field.placeholder);
            row.line->setReadOnly(field.readOnly);
            if (field.password)
                row.line->setEchoMode(QLineEdit::Password);
            form->addRow(field.label, row.line);
        }
        m_rows.append(row);
    }
    layout->addLayout(form);

    m_error = new QLabel(this);
    m_error->setWordWrap(true);
    m_error->setStyleSheet(QStringLiteral("color:%1;font-size:12px;")
                               .arg(QString::fromLatin1(theme::kVermilion)));
    m_error->hide();
    layout->addWidget(m_error);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("确定"));
    buttons->button(QDialogButtonBox::Ok)->setObjectName(QStringLiteral("primary"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    if (!m_rows.isEmpty()) {
        if (m_rows.first().line)
            m_rows.first().line->setFocus();
        else if (m_rows.first().combo)
            m_rows.first().combo->setFocus();
    }
}

QString FormDialog::value(const QString &key) const
{
    for (const Row &row : m_rows) {
        if (row.field.key != key)
            continue;
        if (row.combo)
            return row.combo->currentText();
        if (row.line)
            return row.line->text();
    }
    return {};
}

void FormDialog::setError(const QString &message)
{
    m_error->setText(message);
    m_error->setVisible(!message.isEmpty());
}

bool confirm(QWidget *parent, const QString &title, const QString &text, const QString &okText)
{
    QMessageBox box(parent);
    box.setWindowTitle(title);
    box.setText(title);
    box.setInformativeText(text);
    box.setIcon(QMessageBox::Question);
    auto *ok = box.addButton(okText, QMessageBox::AcceptRole);
    box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(ok);
    box.exec();
    return box.clickedButton() == ok;
}

void notify(QWidget *parent, const QString &title, const QString &text)
{
    QMessageBox box(parent);
    box.setWindowTitle(title);
    box.setText(title);
    box.setInformativeText(text);
    box.setIcon(QMessageBox::Information);
    box.addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
    box.exec();
}

} // namespace ov::ui
