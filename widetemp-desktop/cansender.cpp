#include "cansender.h"
#include "networkmanager.h"
#include <QByteArray>
#include "configmanager.h"
#include <QDebug>

CanSender::CanSender(NetworkManager* nm, QObject* parent)
    : QObject(parent), m_nm(nm)
{
    auto cfg = ConfigManager::instance();
    if (!cfg->canSendTargets().isEmpty()) {
        const auto& t = cfg->canSendTargets().first();
        m_targetAddr = QHostAddress(t.address);
        m_targetPort = t.port;
    } else {
        qWarning() << "[CanSender] 未配置 canSendTargets，使用默认地址 192.168.60.100:4001";
        m_targetAddr = QHostAddress("192.168.60.100");
        m_targetPort = 4001;
    }
    //qDebug() << "[CanSender] 发送目标:" << m_targetAddr.toString() << ":" << m_targetPort;
}

//生命信号
static quint8 s_lifeSignal = 0;

void CanSender::sendTemperature(quint8 tempRaw, quint8 cabinetNo) {
    QByteArray buf;
    buf.resize(1 + 4 + 8);
    quint8* p = reinterpret_cast<quint8*>(buf.data());
    //帧信息
    p[0] = 0xA8;
    quint32 canId = 0x10FE0000;
    p[1] = (canId>>24)&0xFF;
    p[2] = (canId>>16)&0xFF;
    p[3] = (canId>>8 )&0xFF;
    p[4] = canId & 0xFF;
    p[5]  = 0x00;            // Byte1
    p[6]  = 0x02;            // Byte2
    p[7]  = 0x00;            // Byte3
    p[8]  = tempRaw + 40;    // Byte4
    p[9]  = 0x00;            // Byte5
    p[10] = ++s_lifeSignal;  // Byte6
    p[11] = cabinetNo;       // Byte7

    quint8 sum = 0;
    for (int i = 5; i <= 11; ++i) sum += p[i];
    p[12] = sum;             // Byte8 校验

    m_nm->sendUdp(buf, m_targetAddr, m_targetPort);
}

void CanSender::sendTime(int year, int month, int day, int hour, int minute, int second) {
    QByteArray buf;
    buf.resize(1 + 4 + 8);
    quint8* p = reinterpret_cast<quint8*>(buf.data());
    p[0] = 0xA8;

    quint32 canId = 0x10FF0000;
    p[1] = (canId>>24)&0xFF;
    p[2] = (canId>>16)&0xFF;
    p[3] = (canId>>8 )&0xFF;
    p[4] = canId & 0xFF;

    quint16 y = quint16(year);
    p[5]  = (y>>8)&0xFF;
    p[6]  = y & 0xFF;
    p[7]  = month;
    p[8]  = day;
    p[9]  = hour;
    p[10] = minute;
    p[11] = second;

    quint8 sum = 0;
    for (int i = 5; i <= 11; ++i) sum += p[i];
    p[12] = sum;
    m_nm->sendUdp(buf, m_targetAddr, m_targetPort);
}
