// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "fluentmotion.h"
#include "fluentui.h"

#include <QAbstractButton>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMessageBox>
#include <QObject>
#include <QPushButton>
#include <QString>
#include <QStyle>
#include <QWidget>

namespace UiDialogs {

inline void applyDialogChrome(QMessageBox &box, QMessageBox::Icon icon)
{
    const bool dark = qGray(box.palette().color(QPalette::Base).rgb()) < 128;
    if (icon != QMessageBox::NoIcon)
        box.setIconPixmap(FluentUI::statusIcon(icon, box.palette(), dark));
    if (auto *lbl = box.findChild<QLabel *>(QStringLiteral("qt_msgbox_label")))
        lbl->setMinimumWidth(340);
    FluentMotion::attachModalMotion(&box);
}

inline bool confirm(QWidget *parent,
                    const QString &title,
                    const QString &text,
                    const QString &confirmText,
                    const QString &cancelText = QObject::tr("取消"),
                    QMessageBox::Icon icon = QMessageBox::Question,
                    const QString &informativeText = {},
                    QMessageBox::StandardButton confirmButton = QMessageBox::Yes,
                    bool destructive = false)
{
    QMessageBox box(icon, title, text, confirmButton | QMessageBox::Cancel, parent);
    box.setTextFormat(Qt::PlainText);
    if (!informativeText.isEmpty())
        box.setInformativeText(informativeText);
    if (auto *ok = box.button(confirmButton)) {
        ok->setText(confirmText);
        if (destructive) {
            ok->setProperty("destructivePrimary", true);
            ok->style()->unpolish(ok);
            ok->style()->polish(ok);
        }
    }
    if (auto *cancel = box.button(QMessageBox::Cancel))
        cancel->setText(cancelText);
    box.setDefaultButton(QMessageBox::Cancel);
    box.setEscapeButton(QMessageBox::Cancel);
    applyDialogChrome(box, icon);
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
    applyDialogChrome(box, QMessageBox::Warning);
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
