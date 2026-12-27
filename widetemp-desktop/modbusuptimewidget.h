// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef MODBUSUPTIMEWIDGET_H
#define MODBUSUPTIMEWIDGET_H

#include "maintenanceendpoint.h"
#include "modbussession.h"
#include "detectortelemetry.h"
#include "detectorreadoutstyle.h"
#include "modbusreadtags.h"

class DetectorPanel;
class DeviceConfigDraftWidget;

#include <QByteArray>
#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>
#include <QWidget>

class DeviceRestartButton;
class DeviceFactoryRestoreButton;
class QLabel;
class QPushButton;

class ModbusUptimeWidget : public QWidget, private ModbusMonitor
{
    Q_OBJECT

public:
    explicit ModbusUptimeWidget(QWidget *parent = nullptr,
                                QHostAddress address = {},
                                quint16 port = 502);
    ~ModbusUptimeWidget() override;
    int displayCount() const;
    void setDisplayCount(int count);
    void reloadDisplayCount();
    void setReadoutUnits(const DetectorReadoutStyle::Units &units);
    void refreshMaintenanceTarget();

signals:
    void alarmThresholdsChanged(int warning, int alarm);
    void detectorSnapshotReceived(const DetectorTelemetry::Snapshot &snapshot);
    void detectorStreamInterrupted(const QDateTime &atUtc);

private:
    enum class ConnectionState { Idle, Connecting, Connected, RetryWait };

    enum class Read { None, Uptime, Detectors, Versions, Capability, Restart, FactoryCapability, FactoryRestore };

    void startConnection();
    void connectSocket();
    void handleConnectionLoss(const QString &reason);
    void resetSocket();
    ModbusReadTags::Block readBlock(Read read) const;
    void sendRead(Read read);
    void receiveRead();
    void setConnectionStatus(const QString &status, const QString &detail = {});
    void stopConnection(const QString &status, const QString &detail = {});
    void clearBoardStatus();

    void invalidateDetectors(const QString &reason, bool disconnected = false);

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
    DeviceConfigDraftWidget *m_configPanel = nullptr;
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
    QLabel *m_value;
    QLabel *m_state;
    QLabel *m_targetState;
    QLabel *m_appVersion;
    QLabel *m_bootVersion;
    QLabel *m_boardStatus;
    QLabel *m_boardFaults;
    QPushButton *m_connectButton;
    QPushButton *m_disconnectButton;
    DetectorPanel *m_detectorPanel;
    bool m_detectorStreamActive = false;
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
    void keepCommandFocus(QWidget *disabling, QWidget *preferred = nullptr);
    void finishRestart();
    void finishFactoryRestore();
    QHostAddress requestedAddress() const;
    bool restartTargetMatches() const;
    DeviceRestartButton *m_restartButton = nullptr;
    DeviceFactoryRestoreButton *m_factoryRestoreButton = nullptr;
    bool m_probeSupported = true;
    bool m_capable = false;
    quint64 m_restartRequestId = 0;
    bool m_factoryProbeSupported = true;
    bool m_factoryProbeRejected = false;
    bool m_factoryCapable = false;
    quint64 m_factoryRestoreRequestId = 0;
};

#endif
