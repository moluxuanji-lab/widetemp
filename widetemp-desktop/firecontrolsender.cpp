#include "firecontrolsender.h"
#include "configmanager.h"
#include "networkmanager.h"
#include <QDebug>
#include <QVariant>
#include <QNetworkInterface>
#include <QAbstractSocket>

FireControlSender::FireControlSender(NetworkManager* nm, QObject* parent)
    : QObject(parent), m_nm(nm)
{
    auto cfg = ConfigManager::instance()->fireControl();
    m_targetAddr = QHostAddress(cfg.multicastAddr);
    m_targetPort = cfg.port;
    m_littleEndian = cfg.littleEndian;
    m_heartbeat = 0;
    m_fireMask = 0;
    m_probeMask = 0;
    m_resetMask = 0;

    if (m_targetAddr.isNull() || m_targetPort == 0) {
        // qWarning() << "[FireControlSender] 目标组播地址/端口无效:"
        //            << "addr=" << cfg.multicastAddr
        //            << "port=" << cfg.port;
    } else {
        // qDebug() << "[FireControlSender] target multicast:"
        //          << m_targetAddr.toString() << ":" << m_targetPort
        //          << "littleEndian=" << m_littleEndian;
    }
}

void FireControlSender::setBatteryFireMask(quint8 mask)   { m_fireMask = mask & 0x0F; }
void FireControlSender::setProbeIsolationMask(quint8 mask){ m_probeMask = mask; }
void FireControlSender::setBatteryResetMask(quint8 mask)  { m_resetMask = mask & 0x0F; }

void FireControlSender::sendPacket()
{
    QByteArray buf(64, 0);
    quint8* p = reinterpret_cast<quint8*>(buf.data());

    //固定头
    p[0] = 0xAA;  p[1] = 0xAA;
    quint16 length = 64;
    if (m_littleEndian) { p[2]=length&0xFF; p[3]=length>>8; }
    else                { p[2]=length>>8;   p[3]=length&0xFF; }

    p[4] = 0x02;  p[5] = 0x04;
    //心跳自动递增
    if (++m_heartbeat == 0) m_heartbeat = 1;
    if (m_littleEndian) { p[6]=m_heartbeat&0xFF; p[7]=m_heartbeat>>8; }
    else                { p[6]=m_heartbeat>>8;   p[7]=m_heartbeat&0xFF; }
    p[10]=0x11; p[11]=0x22; p[12]=0x33; p[13]=0x44;
    p[16] = m_fireMask;
    p[18] = m_probeMask;
    p[22] = m_resetMask;

    //校验：前 62 字节累加和
    //校验：前 62 字节累加和（p[0]~p[61]），p[62],p[63] 放校验
    quint32 sum = 0;
    for (int i = 0; i < 62; ++i) sum += p[i];
    quint16 chk = static_cast<quint16>(sum & 0xFFFF);
    if (m_littleEndian) {
        p[62] = chk & 0xFF;       // low
        p[63] = (chk >> 8) & 0xFF;// high
    } else {
        p[62] = (chk >> 8) & 0xFF;// high
        p[63] = chk & 0xFF;       // low
    }

    if (!m_socket.isOpen()) {
        QHostAddress localAddr;
        QNetworkInterface localIface;
        const auto ifaces = QNetworkInterface::allInterfaces();
        auto pickByPrefix = [&](const QString& prefix) -> bool {
            for (const auto& iface : ifaces) {
                if (!(iface.flags() & QNetworkInterface::IsUp) ||
                    !(iface.flags() & QNetworkInterface::IsRunning) ||
                    (iface.flags() & QNetworkInterface::IsLoopBack))
                    continue;
                for (const auto& entry : iface.addressEntries()) {
                    if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol)
                        continue;
                    const QString ip = entry.ip().toString();
                    if (ip.startsWith(prefix)) {
                        localAddr = entry.ip();
                        localIface = iface;
                        return true;
                    }
                }
            }
            return false;
        };

        if (!pickByPrefix("10.0.")) {
            pickByPrefix("192.168.");
        }

        if (localAddr.isNull()) {
            for (const auto& iface : ifaces) {
                if (!(iface.flags() & QNetworkInterface::IsUp) ||
                    !(iface.flags() & QNetworkInterface::IsRunning) ||
                    (iface.flags() & QNetworkInterface::IsLoopBack))
                    continue;
                for (const auto& entry : iface.addressEntries()) {
                    if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol) {
                        localAddr = entry.ip();
                        localIface = iface;
                        break;
                    }
                }
                if (!localAddr.isNull()) break;
            }
        }

        if (localAddr.isNull() || !localIface.isValid()) {
            qWarning() << "[FireControlSender] 未找到可用 IPv4 网卡，组播可能无法发送";
        }

        if (!m_socket.bind(localAddr, 0, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
            // qWarning() << "[FireControlSender] bind 失败:"
            //            << "localAddr=" << localAddr.toString()
            //            << "err=" << m_socket.errorString();
        } else {
            // qDebug() << "[FireControlSender] bind OK:"
            //          << "localAddr=" << localAddr.toString()
            //          << "iface=" << localIface.humanReadableName();
        }

        if (localIface.isValid()) {
            m_socket.setMulticastInterface(localIface);
            // qDebug() << "[FireControlSender] multicast iface set to:"
            //          << localIface.humanReadableName();
        } else {
            // qWarning() << "[FireControlSender] multicast iface 无效，未设置";
        }
        m_socket.setSocketOption(QAbstractSocket::MulticastTtlOption, QVariant(16));
    }

    qint64 sent = m_socket.writeDatagram(buf, m_targetAddr, m_targetPort);
    if (sent != buf.size()) {
        qWarning() << "[FireControlSender] 发送失败:"
                   << "target=" << m_targetAddr.toString() << ":" << m_targetPort
                   << "err=" << m_socket.errorString();
    } else {
        // qDebug() << "[FireControlSender] 发送OK:"
        //          << "bytes=" << sent
        //          << "to" << m_targetAddr.toString() << ":" << m_targetPort;
    }
}
