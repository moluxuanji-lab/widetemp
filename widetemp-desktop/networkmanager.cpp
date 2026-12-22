#include "networkmanager.h"
#include <QDebug>

NetworkManager::NetworkManager(QObject *parent)
    : QObject(parent)
{
}

NetworkManager::~NetworkManager()
{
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
                    return addr; // 找到匹配的 10.0.x.x 就返回
                }
            }
        }
    }
    return QHostAddress(); // 空表示没找到
}

bool NetworkManager::startListeningCan(const QHostAddress& bindAddr, quint16 port)
{
    if (m_isListeningCan) return true;

    m_udpSocketCan = new QUdpSocket(this);
    bool ok = m_udpSocketCan->bind(bindAddr, port, QUdpSocket::DontShareAddress);
    if (ok) {
        m_isListeningCan = true;
        connect(m_udpSocketCan, &QUdpSocket::readyRead,
                this, &NetworkManager::onCanReadyRead);
        connect(m_udpSocketCan, &QUdpSocket::errorOccurred,
                this, &NetworkManager::onCanSocketError);
        qDebug() << "[NetworkManager] MCU→BMS监听启动:" << bindAddr.toString() << port;
    } else {
        qWarning() << "[NetworkManager] MCU→BMS监听启动失败:" << m_udpSocketCan->errorString();
        stopListeningCan();
    }
    return ok;
}

void NetworkManager::stopListeningCan()
{
    if (m_udpSocketCan) {
        m_udpSocketCan->disconnect(this);
        m_udpSocketCan->close();
        m_udpSocketCan->deleteLater();
        m_udpSocketCan = nullptr;
        m_isListeningCan = false;
    }
}

void NetworkManager::onCanSocketError(QAbstractSocket::SocketError error)
{
    if (!m_isListeningCan || !m_udpSocketCan)
        return;
    const QString reason = m_udpSocketCan->errorString();
    qWarning() << "[NetworkManager] MCU→BMS监听异常:" << error << reason;
    stopListeningCan();
    emit signalCanListenError(reason);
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
