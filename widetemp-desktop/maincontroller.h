#ifndef MAINCONTROLLER_H
#define MAINCONTROLLER_H

#include <QObject>
#include "networkmanager.h"
#include "canreceiver.h"
#include "cansender.h"

#define CAN_FILTER_BY_IP  1 // CAN转为的UDP是否进行地址过滤

class MainController : public QObject
{
    Q_OBJECT

public:
    explicit MainController(QObject *parent = nullptr);
    CanReceiver* m_canReceiver = nullptr;
    CanSender* m_canSender = nullptr;
    NetworkManager* networkManager() const { return m_networkManager; }

public slots:
    bool startCanMonitoring();  // CAN MCU→BMS
    void stopCanMonitoring();

private slots:
    void onCanUdpReceived(const QByteArray &data, const QHostAddress &sender);
    void onCanListenError(const QString &reason);

signals:
    void signalStatusChanged(const QString &msg);
    void signalCanListenError(const QString &reason);
    void signalCanMonitoringChanged(bool active);

private:
    NetworkManager *m_networkManager = nullptr;
};

#endif // MAINCONTROLLER_H
