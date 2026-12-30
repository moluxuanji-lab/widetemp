// SPDX-License-Identifier: GPL-3.0-or-later
#include "devicefactoryrestorebutton.h"
#include "dialoghelper.h"
#include <QStyle>

#include <QMessageBox>

DeviceFactoryRestoreButton::DeviceFactoryRestoreButton(QWidget *parent)
    : QPushButton(tr("恢复出厂固件"), parent)
{
    setObjectName(QStringLiteral("deviceFactoryRestoreButton"));
    setAutoDefault(false);
    updateAvailability();
    connect(this, &QPushButton::clicked, this, &DeviceFactoryRestoreButton::confirmFactoryRestore);
}

void DeviceFactoryRestoreButton::setFactoryRestoreAvailable(bool available)
{
    m_available = available;
    if (!available && m_confirmation)
        m_confirmation->reject();
    updateAvailability();
}

void DeviceFactoryRestoreButton::setTargetAddress(const QString &address)
{
    if (m_targetAddress == address)
        return;
    if (m_confirmation)
        m_confirmation->reject();
    m_targetAddress = address;
}

void DeviceFactoryRestoreButton::finishFactoryRestoreRequest(quint64 requestId)
{
    if (m_pendingRequestId == 0 || requestId != m_pendingRequestId)
        return;
    m_pendingRequestId = 0;
    updateAvailability();
}

void DeviceFactoryRestoreButton::confirmFactoryRestore()
{
    if (!m_available || !isEnabled() || m_pendingRequestId != 0 || m_confirmation)
        return;

    const auto message = tr("恢复出厂固件会回退到factory固件并重启设备，请确认是否恢复？");
    auto *dialog = new QMessageBox(QMessageBox::Warning, tr("恢复出厂固件"), message,
                                   QMessageBox::Ok | QMessageBox::Cancel, this);
    dialog->setTextFormat(Qt::PlainText);
    m_confirmation = dialog;
    dialog->setObjectName(QStringLiteral("deviceFactoryRestoreConfirmation"));
    dialog->setWindowModality(Qt::WindowModal);
    if (auto *ok = dialog->button(QMessageBox::Ok)) {
        ok->setText(tr("恢复出厂固件"));
        ok->setProperty("destructivePrimary", true);
        ok->style()->unpolish(ok);
        ok->style()->polish(ok);
    }
    dialog->button(QMessageBox::Cancel)->setText(tr("取消"));
    dialog->setDefaultButton(QMessageBox::Cancel);
    dialog->setEscapeButton(QMessageBox::Cancel);
    UiDialogs::applyDialogChrome(*dialog, QMessageBox::Warning);
    connect(dialog, &QMessageBox::finished, this, [this, dialog](int result) {
        const bool confirmed = result == QMessageBox::Ok &&
                               dialog->clickedButton() == dialog->button(QMessageBox::Ok);
        m_confirmation.clear();
        dialog->deleteLater();
        if (!confirmed || !m_available || !isEnabled() || m_pendingRequestId != 0)
            return;

        if (++m_lastRequestId == 0)
            ++m_lastRequestId;
        m_pendingRequestId = m_lastRequestId;
        emit confirmationFocusHandoffRequested();
        updateAvailability();
        emit factoryRestoreRequested(m_pendingRequestId);
    });
    dialog->open();
}

void DeviceFactoryRestoreButton::updateAvailability()
{
    setEnabled(m_available && m_pendingRequestId == 0);
    setToolTip(m_pendingRequestId != 0 ? tr("等待恢复出厂固件请求结果")
              : m_available ? tr("用 factory 分区固件恢复出厂，需要确认")
              : tr("当前没有可用的恢复出厂固件通道"));
}
