// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef MODBUSUPTIMEWIDGET_H
#define MODBUSUPTIMEWIDGET_H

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
                                QHostAddress address = QHostAddress(QStringLiteral("192.168.123.100")),
                                quint16 port = 502);
    ~ModbusUptimeWidget() override;

private:
    void startConnection();
    void sendRead();
    void startRead(QByteArray request);
    void receiveRead();
    void stopConnection(const QString &status);

    QTcpSocket m_socket;
    QTimer m_pollTimer;
    QTimer m_deadline;
    const QHostAddress m_address;
    const quint16 m_port;
    QLabel *m_value;
    QLabel *m_state;
    QLabel *m_appVersion;
    QLabel *m_bootVersion;
    QPushButton *m_connectButton;
    QPushButton *m_disconnectButton;
    QByteArray m_response;
    quint16 m_transaction = 0;
    bool m_active = false;
    bool m_pending = false;
    bool m_pendingVersion = false;
    bool m_versionRead = false;
};

#endif
