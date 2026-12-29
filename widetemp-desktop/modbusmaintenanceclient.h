// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef MODBUSMAINTENANCECLIENT_H
#define MODBUSMAINTENANCECLIENT_H

#include "maintenanceendpoint.h"
#include "modbussession.h"
#include "detectortelemetry.h"
#include "modbusreadtags.h"
#include <QByteArray>
#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>

class ModbusMaintenanceClient final : public QObject, public ModbusMonitor
{
    Q_OBJECT
public:
    ModbusMaintenanceClient(QHostAddress address, quint16 port);
    ~ModbusMaintenanceClient() override;
    void startConnection();
    void disconnectDevice() { stopConnection(tr("已断开")); }
    void refreshMaintenanceTarget();
    void requestRestart(quint64 id);
    void requestFactoryRestore(quint64 id);

    enum class Indicator { Unknown, Normal, Alert };
signals:
    void activeChanged(bool active);
    void sessionStarted(const QString &address);
    void statusChanged(const QString &status, const QString &detail);
    void configurationReady(bool ready);
    void configurationEndpoint(const QString &endpoint);
    void configurationFinished();
    void restartAvailable(bool available);
    void factoryRestoreAvailable(bool available);
    void restartFinished(quint64 id);
    void factoryRestoreFinished(quint64 id);
    void resetDetectorCache();
    void detectorsUpdated(const DetectorTelemetry::Snapshot &snapshot);
    void detectorsUnavailable(const QString &reason, bool disconnected = false);
    void uptimeChanged(const QString &text);
    void targetChanged(const QString &text);
    void applicationVersionChanged(const QString &text);
    void bootVersionChanged(const QString &text);
    void boardStatusChanged(const QString &text, Indicator state = Indicator::Unknown);
    void boardFaultsChanged(const QString &text, Indicator state = Indicator::Unknown);

private:
    enum class ConnectionState { Idle, Connecting, Connected, RetryWait };

    enum class Read { None, Uptime, Detectors, Versions, Capability, Restart, FactoryCapability, FactoryRestore };

    void connectSocket();
    void handleConnectionLoss(const QString &reason);
    void resetSocket();
    ModbusReadTags::Block readBlock(Read read) const;
    void sendRead(Read read);
    void receiveRead();
    void setConnectionStatus(const QString &status, const QString &detail = {});
    void stopConnection(const QString &status, const QString &detail = {});
    void clearBoardStatus();


    bool canConfigure() const override;
    QTcpSocket *configSocket() override { return &m_socket; }
    quint16 nextTransaction() override { return ++m_transaction; }
    void submitConfig(QObject *context, ModbusConfigExchange exchange) override;
    void finishConfig(bool synchronized) override;
    void beginConfigIfIdle();
    void cancelConfig();
    std::optional<ModbusConfigExchange> m_config;
    QString m_beforeConfig;
    QMetaObject::Connection m_configDestroyed;
    QString m_status;
    bool m_sessionReady = false;
    ModbusSession m_session;
    QTcpSocket m_socket;
    QTimer m_pollTimer;
    QTimer m_deadline;
    QTimer m_retryTimer;
    QTimer m_startupDeadline;
    QString m_startupFailure;
    const QHostAddress m_fixedAddress;
    QHostAddress m_sessionAddress;
    const quint16 m_port;
    bool m_telemetryUnsupported = false;
    bool m_detectorNext = false;
    bool m_versionRead = false;
    QByteArray m_response;
    quint16 m_transaction = 0;
    ConnectionState m_connectionState = ConnectionState::Idle;
    int m_retryIndex = 0;
    bool m_hadConnection = false;
    bool m_uptimeOnly = false;
    Read m_pending = Read::None;
    void receiveRestartOperation();
    void finishRestart();
    void finishFactoryRestore();
    QHostAddress requestedAddress() const;
    bool restartTargetMatches() const;
    bool m_probeSupported = true;
    bool m_restartProbeRejected = false;
    bool m_capable = false;
    quint64 m_restartRequestId = 0;
    bool m_factoryProbeSupported = true;
    bool m_factoryProbeRejected = false;
    bool m_factoryCapable = false;
    quint64 m_factoryRestoreRequestId = 0;
};

#endif
