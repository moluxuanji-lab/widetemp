#include "cansender.h"
#include <array>

namespace {
QByteArray payload(std::array<quint8,8> bytes)
{
    for (int i=0;i<7;++i) bytes[7]+=bytes[i];
    return QByteArray(reinterpret_cast<const char *>(bytes.data()),8);
}
}

bool CanSender::sendTemperature(quint8 temp,quint8 cabinet)
{
    return bus->send(0x10fe0000,payload({0,2,0,quint8(temp+40),0,++life,cabinet,0}));
}

bool CanSender::sendTime(int year,int month,int day,int hour,int minute,int second)
{
    return bus->send(0x10ff0000,payload({quint8(year>>8),quint8(year),quint8(month),quint8(day),
                                        quint8(hour),quint8(minute),quint8(second),0}));
}
