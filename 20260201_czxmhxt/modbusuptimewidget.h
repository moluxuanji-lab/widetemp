// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef MODBUSUPTIMEWIDGET_H
#define MODBUSUPTIMEWIDGET_H

#include "detectortelemetry.h"

#include <QByteArray>
#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>
#include <QWidget>

class DetectorPanel;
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

signals:
    void detectorSnapshotReceived(const DetectorTelemetry::Snapshot &snapshot);
    void detectorStreamInterrupted(const QDateTime &atUtc);

private:
    enum class ReadKind { None, Uptime, Detectors };
    void startConnection();
    void sendRead();
    void sendRequest(ReadKind kind);
    void receiveRead();
    void stopConnection(const QString &status);
    void invalidateDetectors(const QString &reason);

    QTcpSocket m_socket;
    QTimer m_pollTimer;
    QTimer m_deadline;
    const QHostAddress m_address;
    const quint16 m_port;
    QLabel *m_value;
    QLabel *m_state;
    QPushButton *m_connectButton;
    QPushButton *m_disconnectButton;
    DetectorPanel *m_detectorPanel;
    QByteArray m_response;
    quint16 m_transaction = 0;
    bool m_active = false;
    ReadKind m_pending = ReadKind::None;
    bool m_telemetryUnsupported = false;
    bool m_detectorStreamActive = false;
};

#endif
