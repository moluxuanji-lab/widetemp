#ifndef MAINCONTROLLER_H
#define MAINCONTROLLER_H

#include <QObject>
#include "networkmanager.h"
#include "dataparser.h"
#include "devicemodel.h"
#include "devicehealthmonitor.h"
#include "canreceiver.h"
#include "cansender.h"

#define CAN_FILTER_BY_IP  1//CAN转为的UDP是否进行地址过滤

class MainController : public QObject
{
    Q_OBJECT

public:
    explicit MainController(QObject *parent = nullptr);
    DeviceHealthMonitor* healthMonitor() const { return m_healthMonitor; }
    CanReceiver* m_canReceiver = nullptr;
    CanSender* m_canSender = nullptr;
    NetworkManager* networkManager() const { return m_networkManager; }

public slots:
    void startFireMonitoring(); //灭火控制器
    void stopFireMonitoring();

    bool startCanMonitoring();  //CAN MCU→BMS
    void stopCanMonitoring();

private slots:
    void onRawDataReceived(const QByteArray &data, const QHostAddress &sender);
    void onCanUdpReceived(const QByteArray &data, const QHostAddress &sender);

signals:
    void signalStatusChanged(const QString &msg, bool started);
    void signalDeviceStatusUpdate(const DeviceStatus &status);

private:
    NetworkManager *m_networkManager = nullptr;
    DataParser *m_dataParser = nullptr;
    DeviceHealthMonitor* m_healthMonitor = nullptr;

};

#endif // MAINCONTROLLER_H
