// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DEVICEFACTORYRESTOREBUTTON_H
#define DEVICEFACTORYRESTOREBUTTON_H

#include <QPointer>
#include <QPushButton>

class QMessageBox;

class DeviceFactoryRestoreButton : public QPushButton
{
    Q_OBJECT

public:
    explicit DeviceFactoryRestoreButton(QWidget *parent = nullptr);

    // Availability comes from the board's reported factory-restore capability.
    void setFactoryRestoreAvailable(bool available);
    void setTargetAddress(const QString &address);
    void finishFactoryRestoreRequest(quint64 requestId);

signals:
    // Transfer focus before disabling the confirmed command button.
    void confirmationFocusHandoffRequested();
    void factoryRestoreRequested(quint64 requestId);

private:
    void confirmFactoryRestore();
    void updateAvailability();

    QPointer<QMessageBox> m_confirmation;
    QString m_targetAddress;
    bool m_available = false;
    quint64 m_lastRequestId = 0;
    quint64 m_pendingRequestId = 0;
};

#endif
