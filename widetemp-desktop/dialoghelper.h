// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractButton>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QObject>
#include <QPushButton>
#include <QString>
#include <QWidget>

namespace UiDialogs {

inline bool confirm(QWidget *parent,
                    const QString &title,
                    const QString &text,
                    const QString &confirmText,
                    const QString &cancelText = QObject::tr("取消"),
                    QMessageBox::Icon icon = QMessageBox::Question,
                    const QString &informativeText = {},
                    QMessageBox::StandardButton confirmButton = QMessageBox::Yes)
{
    QMessageBox box(icon, title, text, confirmButton | QMessageBox::Cancel, parent);
    box.setTextFormat(Qt::PlainText);
    if (!informativeText.isEmpty())
        box.setInformativeText(informativeText);
    if (auto *ok = box.button(confirmButton))
        ok->setText(confirmText);
    if (auto *cancel = box.button(QMessageBox::Cancel))
        cancel->setText(cancelText);
    box.setDefaultButton(QMessageBox::Cancel);
    box.setEscapeButton(QMessageBox::Cancel);
    const int result = box.exec();
    return result == confirmButton && box.clickedButton() == box.button(confirmButton);
}

inline void warning(QWidget *parent, const QString &title, const QString &text)
{
    QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::Ok, parent);
    box.setTextFormat(Qt::PlainText);
    if (auto *ok = box.button(QMessageBox::Ok))
        ok->setText(QObject::tr("确定"));
    box.setDefaultButton(QMessageBox::Ok);
    box.exec();
}

inline void localizeButtonBox(QDialogButtonBox *box)
{
    if (!box)
        return;
    if (auto *ok = box->button(QDialogButtonBox::Ok))
        ok->setText(QObject::tr("确定"));
    if (auto *cancel = box->button(QDialogButtonBox::Cancel))
        cancel->setText(QObject::tr("取消"));
    if (auto *yes = box->button(QDialogButtonBox::Yes))
        yes->setText(QObject::tr("是"));
    if (auto *no = box->button(QDialogButtonBox::No))
        no->setText(QObject::tr("否"));
}

} // namespace UiDialogs
