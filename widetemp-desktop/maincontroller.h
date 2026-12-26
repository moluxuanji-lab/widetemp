#pragma once
#include "canreceiver.h"
#include "cansender.h"

class MainController : public QObject {
    Q_OBJECT
public:
    explicit MainController(QObject *parent=nullptr, std::unique_ptr<CanDriver> driver={});
    CanBus *bus;
    CanReceiver *m_canReceiver;
    CanSender *m_canSender;
    bool startCanMonitoring();
    void stopCanMonitoring();
signals:
    void signalCanListenError(const QString &reason);
    void signalCanRouteChanged();
    void signalCanStopped();
private:
    bool monitoring=false;
};
