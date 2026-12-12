#include "networkmanager.h"
#include <QDebug>

NetworkManager::NetworkManager(QObject *parent)
    : QObject(parent)
{
}

NetworkManager::~NetworkManager()
{
    stopListeningFire();
    stopListeningCan();
}

QHostAddress NetworkManager::findPreferredIPv4()
{
    const auto ifaces = QNetworkInterface::allInterfaces();
    for (const auto& iface : ifaces) {
        if (!(iface.flags() & QNetworkInterface::IsUp) ||
            !(iface.flags() & QNetworkInterface::IsRunning))
            continue;

        for (const auto& entry : iface.addressEntries()) {
            QHostAddress addr = entry.ip();
            if (addr.protocol() == QAbstractSocket::IPv4Protocol) {
                QString ipStr = addr.toString();
                if (ipStr.startsWith("10.0.")) {
                    return addr; //找到匹配的10.0.x.x就返回
                }
            }
        }
    }
    return QHostAddress(); //空表示没找到
}

bool NetworkManager::startListeningFire(const QHostAddress& bindAddr, quint16 port)
{
    if (m_isListeningFire) return true;

    m_udpSocketFire = new QUdpSocket(this);
    bool ok = m_udpSocketFire->bind(bindAddr, port, QUdpSocket::ShareAddress);
    if (ok) {
        m_isListeningFire = true;
        connect(m_udpSocketFire, &QUdpSocket::readyRead,
                this, &NetworkManager::onFireReadyRead);
        qDebug() << "[NetworkManager] 灭火控制器监听启动:" << bindAddr.toString() << port;
    } else {
        qWarning() << "[NetworkManager] 灭火控制器监听启动失败:" << m_udpSocketFire->errorString();
        stopListeningFire();
    }
    return ok;
}

bool NetworkManager::startListeningCan(const QHostAddress& bindAddr, quint16 port)
{
    if (m_isListeningCan) return true;

    m_udpSocketCan = new QUdpSocket(this);
    bool ok = m_udpSocketCan->bind(bindAddr, port, QUdpSocket::ShareAddress);
    if (ok) {
        m_isListeningCan = true;
        connect(m_udpSocketCan, &QUdpSocket::readyRead,
                this, &NetworkManager::onCanReadyRead);
        qDebug() << "[NetworkManager] MCU→BMS监听启动:" << bindAddr.toString() << port;
    } else {
        qWarning() << "[NetworkManager] MCU→BMS监听启动失败:" << m_udpSocketCan->errorString();
        stopListeningCan();
    }
    return ok;
}

void NetworkManager::stopListeningFire()
{
    if (m_udpSocketFire) {
        m_udpSocketFire->close();
        m_udpSocketFire->deleteLater();
        m_udpSocketFire = nullptr;
        m_isListeningFire = false;
    }
}

void NetworkManager::stopListeningCan()
{
    if (m_udpSocketCan) {
        m_udpSocketCan->close();
        m_udpSocketCan->deleteLater();
        m_udpSocketCan = nullptr;
        m_isListeningCan = false;
    }
}

void NetworkManager::onFireReadyRead()
{
    while (m_udpSocketFire && m_udpSocketFire->hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize(int(m_udpSocketFire->pendingDatagramSize()));
        QHostAddress sender;
        quint16 senderPort = 0;
        m_udpSocketFire->readDatagram(datagram.data(), datagram.size(), &sender, &senderPort);

        qDebug() << "[Fire] UDP from" << sender.toString() << ":" << senderPort
                 << "size=" << datagram.size() << "hex=" << datagram.toHex(' ');

        emit signalRawDataReceived(datagram, sender);
    }
}

void NetworkManager::onCanReadyRead()
{
    while (m_udpSocketCan && m_udpSocketCan->hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize(int(m_udpSocketCan->pendingDatagramSize()));
        QHostAddress sender;
        quint16 senderPort = 0;
        m_udpSocketCan->readDatagram(datagram.data(), datagram.size(), &sender, &senderPort);

        qDebug() << "[CAN] UDP from" << sender.toString() << ":" << senderPort
                 << "size=" << datagram.size() << "hex=" << datagram.toHex(' ');

        emit signalCanUdpReceived(datagram, sender);
    }
}

bool NetworkManager::sendUdp(const QByteArray &data,
                             const QHostAddress &targetAddr,
                             quint16 targetPort)
{
    if (!m_udpSocketTx) {
        m_udpSocketTx = new QUdpSocket(this);

        QHostAddress preferred = findPreferredIPv4();
        if (!preferred.isNull()) {
            m_udpSocketTx->bind(preferred, 0);
        } else {
            m_udpSocketTx->bind(QHostAddress::AnyIPv4, 0);
        }
    }

    qint64 sent = m_udpSocketTx->writeDatagram(data, targetAddr, targetPort);
    return sent == data.size();
}
