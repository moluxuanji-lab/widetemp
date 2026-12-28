#include "maincontroller.h"

MainController::MainController(QObject *parent,std::unique_ptr<CanDriver> driver)
    : QObject(parent), bus(new CanBus(this,std::move(driver))),
      m_canReceiver(new CanReceiver(this)), m_canSender(new CanSender(bus,this))
{
    connect(bus,&CanBus::received,this,[this](const QByteArray &data) {
        if (monitoring) m_canReceiver->handleFrame(data,bus->source());
    });
    connect(bus,&CanBus::changed,this,[this] {
        if (!bus->ready() && monitoring) {
            stopCanMonitoring();
            if (bus->routeSwitching())
                emit signalCanRouteChanged();
            else if (bus->userStopped())
                emit signalCanStopped();
            else
                emit signalCanListenError(tr("CAN 通道已关闭，请检查 CAN 网关"));
        }
    });
}

bool MainController::startCanMonitoring()
{
    if (!bus->ready()) return false;
    if (!monitoring) m_canReceiver->resetSession();
    monitoring=true;
    return true;
}

void MainController::stopCanMonitoring()
{
    monitoring=false;
    m_canReceiver->resetSession();
}
