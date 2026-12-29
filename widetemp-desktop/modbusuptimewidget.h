// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef MODBUSUPTIMEWIDGET_H
#define MODBUSUPTIMEWIDGET_H

#include "modbusmaintenanceclient.h"
#include "detectorreadoutstyle.h"

class DetectorPanel;
class DeviceConfigDraftWidget;

#include <QWidget>

class DeviceRestartButton;
class DeviceFactoryRestoreButton;
class QLabel;
class QPushButton;

class ModbusUptimeWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ModbusUptimeWidget(QWidget *parent = nullptr,
                                QHostAddress address = {},
                                quint16 port = 502);
    void setReadoutUnits(const DetectorReadoutStyle::Units &units);
    void refreshMaintenanceTarget();
    int cachedDetectorCount() const;

signals:
    void detectorCountChanged(int count);
    void alarmThresholdsChanged(int warning, int alarm);
    void configurationFinished();

private:
    void bindClient();
    ModbusMaintenanceClient m_client;
    DeviceConfigDraftWidget *m_configPanel = nullptr;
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
    void keepCommandFocus(QWidget *disabling, QWidget *preferred = nullptr);
    DeviceRestartButton *m_restartButton = nullptr;
    DeviceFactoryRestoreButton *m_factoryRestoreButton = nullptr;
};

#endif
