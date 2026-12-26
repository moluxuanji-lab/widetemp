#pragma once
#include "canbus.h"

class CanSender : public QObject {
    Q_OBJECT
public:
    explicit CanSender(CanBus *channel, QObject *parent=nullptr) : QObject(parent),bus(channel) {}
    CanBus *const bus;
    bool sendTemperature(quint8 tempRaw, quint8 cabinetNo);
    bool sendTime(int year, int month, int day, int hour, int minute, int second);
private:
    quint8 life=0;
};
