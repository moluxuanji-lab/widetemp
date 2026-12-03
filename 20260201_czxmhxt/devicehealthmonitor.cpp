#include "devicehealthmonitor.h"
#include "configmanager.h"
#include <QDebug>

DeviceHealthMonitor::DeviceHealthMonitor(QObject* parent)
    : QObject(parent)
{
    //从配置读取超时时间
    m_timeoutSec = ConfigManager::instance()->timeoutSec();
    connect(&m_timer, &QTimer::timeout, this, &DeviceHealthMonitor::checkDevices);
    m_timer.start(1000);//每秒检查一次
}

void DeviceHealthMonitor::updateHeartbeat(const QString& deviceName)
{
    auto& node = m_heartbeatMap[deviceName];
    node.lastReceived = QDateTime::currentDateTime();
    if (!node.online) {
        node.online = true;
        emit signalDeviceOnline(deviceName);
        //qDebug() << "[HealthMonitor]" << deviceName << "→ 在线";
    }
}

void DeviceHealthMonitor::checkDevices()
{
    QDateTime now = QDateTime::currentDateTime();
    for (auto it = m_heartbeatMap.begin(); it != m_heartbeatMap.end(); ++it) {
        int elapsed = it->lastReceived.isValid() ? it->lastReceived.secsTo(now) : m_timeoutSec + 1;
        if (elapsed > m_timeoutSec) {
            if (it->online) {
                it->online = false;
                emit signalDeviceOffline(it.key());
                //qDebug() << "[HealthMonitor]" << it.key() << "→ 离线, 超时" << elapsed << "秒";
            }
        }
    }
}
