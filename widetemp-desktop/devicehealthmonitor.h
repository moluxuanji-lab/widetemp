#ifndef DEVICEHEALTHMONITOR_H
#define DEVICEHEALTHMONITOR_H

#include <QObject>
#include <QMap>
#include <QSet>
#include <QTimer>
#include <QDateTime>

struct DeviceHeartbeat {
    QDateTime lastReceived;
    bool online = false;
};

class DeviceHealthMonitor : public QObject {
    Q_OBJECT
public:
    explicit DeviceHealthMonitor(QObject* parent = nullptr);
    void updateHeartbeat(const QString& deviceName);
    void setTimeoutSeconds(int sec) { m_timeoutSec = sec; }

signals:
    void signalDeviceOffline(const QString& name);
    void signalDeviceOnline(const QString& name);

private slots:
    void checkDevices();

private:
    QMap<QString, DeviceHeartbeat> m_heartbeatMap;
    QSet<QString> m_offlineDevices;
    QTimer m_timer;
    int m_timeoutSec = 12;//离线判断秒数
};

#endif
