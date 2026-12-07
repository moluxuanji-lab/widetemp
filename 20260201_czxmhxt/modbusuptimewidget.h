// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef MODBUSUPTIMEWIDGET_H
#define MODBUSUPTIMEWIDGET_H

#include "maintenanceendpoint.h"

#include <QByteArray>
#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>
#include <QWidget>

class QLabel;
class QPushButton;

class ModbusUptimeWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ModbusUptimeWidget(QWidget *parent = nullptr,
                                QHostAddress address = QHostAddress(QString::fromLatin1(WidetempMaintenance::Address)),
                                quint16 port = 502);
    ~ModbusUptimeWidget() override;

private:
    void startConnection();
    void sendRead();
    void receiveRead();
    void stopConnection(const QString &status);

    QTcpSocket m_socket;
    QTimer m_pollTimer;
    QTimer m_deadline;
    const QHostAddress m_address;
    const quint16 m_port;
    QLabel *m_value;
    QLabel *m_state;
    QPushButton *m_connectButton;
    QPushButton *m_disconnectButton;
    QByteArray m_response;
    quint16 m_transaction = 0;
    bool m_active = false;
    bool m_pending = false;
};

#endif
