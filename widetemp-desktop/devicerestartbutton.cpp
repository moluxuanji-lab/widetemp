// SPDX-License-Identifier: GPL-3.0-or-later
#include "devicerestartbutton.h"

#include <QEvent>
#include <QIcon>
#include <QMessageBox>
#include <QPalette>
#include <QPainter>
#include <QPixmap>

namespace {
constexpr int PowerSize = 16;

QIcon powerIcon(const QColor &color)
{
    QPixmap pixmap(PowerSize * 2, PowerSize * 2);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap));
    painter.drawArc(QRectF(2.75, 4, 10.5, 10.5), 135 * 16, 270 * 16);
    painter.drawLine(QPointF(8, 2), QPointF(8, 8));
    painter.end();
    return QIcon(pixmap);
}
}

DeviceRestartButton::DeviceRestartButton(QWidget *parent)
    : QPushButton(tr("重启"), parent)
{
    setObjectName(QStringLiteral("deviceRestartButton"));
    setIcon(powerIcon(palette().color(QPalette::ButtonText)));
    setIconSize(QSize(PowerSize, PowerSize));
    setAutoDefault(false);
    updateAvailability();
    connect(this, &QPushButton::clicked, this, &DeviceRestartButton::confirmRestart);
}

void DeviceRestartButton::setRestartAvailable(bool available)
{
    m_available = available;
    if (!available && m_confirmation)
        m_confirmation->reject();
    updateAvailability();
}

void DeviceRestartButton::setTargetAddress(const QString &address)
{
    if (m_targetAddress==address)
        return;
    if (m_confirmation)
        m_confirmation->reject();
    m_targetAddress=address;
}

void DeviceRestartButton::finishRestartRequest(quint64 requestId)
{
    if (m_pendingRequestId == 0 || requestId != m_pendingRequestId)
        return;
    m_pendingRequestId = 0;
    updateAvailability();
}

void DeviceRestartButton::changeEvent(QEvent *event)
{
    QPushButton::changeEvent(event);
    if (event->type() == QEvent::PaletteChange)
        setIcon(powerIcon(palette().color(QPalette::ButtonText)));
}

void DeviceRestartButton::confirmRestart()
{
    if (!m_available || !isEnabled() || m_pendingRequestId != 0 || m_confirmation)
        return;

    const auto message=m_targetAddress.isEmpty()
        ? tr("重启会暂时中断设备通信。确认重启当前设备？")
        : tr("重启会暂时中断设备通信。确认重启 %1？").arg(m_targetAddress);
    auto *dialog = new QMessageBox(QMessageBox::Warning, tr("确认重启"),message,
                                   QMessageBox::Ok | QMessageBox::Cancel, this);
    dialog->setTextFormat(Qt::PlainText);
    const bool hadFocus = hasFocus();
    m_confirmation = dialog;
    dialog->setObjectName(QStringLiteral("deviceRestartConfirmation"));
    dialog->setWindowModality(Qt::WindowModal);
    dialog->button(QMessageBox::Ok)->setText(tr("重启"));
    dialog->button(QMessageBox::Cancel)->setText(tr("取消"));
    dialog->setDefaultButton(QMessageBox::Cancel);
    dialog->setEscapeButton(QMessageBox::Cancel);
    connect(dialog, &QMessageBox::finished, this, [this, dialog, hadFocus](int result) {
        const bool confirmed = result == QMessageBox::Ok &&
                               dialog->clickedButton() == dialog->button(QMessageBox::Ok);
        m_confirmation.clear();
        dialog->deleteLater();
        if (!confirmed || !m_available || !isEnabled() || m_pendingRequestId != 0)
            return;

        if (++m_lastRequestId == 0)
            ++m_lastRequestId;
        m_pendingRequestId = m_lastRequestId;
        if (hadFocus)
            emit confirmationFocusHandoffRequested();
        updateAvailability();
        emit restartRequested(m_pendingRequestId);
    });
    dialog->open();
}

void DeviceRestartButton::updateAvailability()
{
    setEnabled(m_available && m_pendingRequestId == 0);
    setToolTip(m_pendingRequestId != 0 ? tr("等待重启请求结果")
              : m_available ? tr("重启设备，需要确认") : tr("当前没有可用的重启通道"));
}
