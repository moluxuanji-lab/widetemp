// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DEVICERESTARTBUTTON_H
#define DEVICERESTARTBUTTON_H

#include <QPointer>
#include <QPushButton>

class QMessageBox;

class DeviceRestartButton : public QPushButton
{
    Q_OBJECT

public:
    explicit DeviceRestartButton(QWidget *parent = nullptr);

    // Availability comes from the board's reported restart capability, never from TCP connection alone.
    void setRestartAvailable(bool available);
    void setTargetAddress(const QString &address);
    void finishRestartRequest(quint64 requestId);

signals:
    // Transfer focus before disabling the confirmed command button.
    void confirmationFocusHandoffRequested();
    // UI intent only. The request ID correlates completion.
    void restartRequested(quint64 requestId);

protected:
    void changeEvent(QEvent *event) override;

private:
    void confirmRestart();
    void updateAvailability();

    QPointer<QMessageBox> m_confirmation;
    QString m_targetAddress;
    bool m_available = false;
    quint64 m_lastRequestId = 0;
    quint64 m_pendingRequestId = 0;
};

#endif
