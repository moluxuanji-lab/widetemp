// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef MODBUSUPTIMEWIDGET_H
#define MODBUSUPTIMEWIDGET_H

#include "maintenanceendpoint.h"

#include <QByteArray>
#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>
#include <QWidget>

class DeviceRestartButton;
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
    enum class ConnectionState { Idle, Connecting, Connected, RetryWait };

    enum class Read { None, Uptime, Diagnostics, Versions
#ifdef WIDETEMP_RESTART_BENCH
        , Capability, Restart
#endif
    };

    void startConnection();
    void connectSocket();
    void handleConnectionLoss(const QString &reason);
    void resetSocket();
    void sendRead(Read read);
    void receiveRead();
    void stopConnection(const QString &status);
    void resetDiagnostics(const QString &status);

    QTcpSocket m_socket;
    QTimer m_pollTimer;
    QTimer m_deadline;
    QTimer m_retryTimer;
    const QHostAddress m_address;
    const quint16 m_port;
    QLabel *m_value;
    QLabel *m_state;
    QLabel *m_appVersion;
    QLabel *m_bootVersion;
    QPushButton *m_connectButton;
    QPushButton *m_disconnectButton;
    QLabel *m_requests;
    QLabel *m_exceptions;
    QLabel *m_diagnosticsState;
    QPushButton *m_refreshDiagnosticsButton;
    QByteArray m_response;
    quint16 m_transaction = 0;
    ConnectionState m_connectionState = ConnectionState::Idle;
    int m_retryIndex = 0;
    bool m_hadConnection = false;
    Read m_pending = Read::None;
    bool m_versionRead = false;
#ifdef WIDETEMP_RESTART_BENCH
    void receiveRestartOperation();
    void finishRestart();
    DeviceRestartButton *m_restartButton = nullptr;
    bool m_probeSupported = true;
    bool m_armed = false;
    quint64 m_restartRequestId = 0;
#endif
};

#endif
