#include "networkmanager.h"
#include <QDebug>

NetworkManager::NetworkManager(QObject *parent)
    : QObject(parent)
{
}

NetworkManager::~NetworkManager()
{
    stopListeningCan();
    if (m_udpSocketTx) {
        m_udpSocketTx->close();
        m_udpSocketTx->deleteLater();
        m_udpSocketTx = nullptr;
    }
}

QVector<NetworkManager::LocalIpv4Option> NetworkManager::availableIpv4Interfaces()
{
    QVector<LocalIpv4Option> options;
    const auto ifaces = QNetworkInterface::allInterfaces();
    for (const auto &iface : ifaces) {
        const auto flags = iface.flags();
        if (!(flags & QNetworkInterface::IsUp)
            || !(flags & QNetworkInterface::IsRunning)
            || (flags & QNetworkInterface::IsLoopBack)) {
            continue;
        }
        const QString name = iface.humanReadableName().isEmpty() ? iface.name() : iface.humanReadableName();
        for (const auto &entry : iface.addressEntries()) {
            const QHostAddress addr = entry.ip();
            if (addr.protocol() == QAbstractSocket::IPv4Protocol) {
                const QString ip = addr.toString();
                options.push_back({QStringLiteral("%1 (%2)").arg(name, ip), ip});
            }
        }
    }
    return options;
}

void NetworkManager::setTxBindAddress(const QHostAddress &addr)
{
    if (m_txBindAddr == addr)
        return;
    m_txBindAddr = addr;
    m_lastTxError.clear();
    if (m_udpSocketTx) {
        m_udpSocketTx->close();
        m_udpSocketTx->deleteLater();
        m_udpSocketTx = nullptr;
    }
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
    m_lastTxError.clear();
    if (!m_udpSocketTx) {
        auto *sock = new QUdpSocket(this);
        const QHostAddress bindAddr = m_txBindAddr.isNull() ? QHostAddress(QHostAddress::AnyIPv4) : m_txBindAddr;
        if (!sock->bind(bindAddr, 0)) {
            m_lastTxError = m_txBindAddr.isNull()
                ? tr("无法创建发送套接字：%1").arg(sock->errorString())
                : tr("无法绑定本机发送网卡 %1：%2").arg(m_txBindAddr.toString(), sock->errorString());
            qWarning() << "[NetworkManager] UDP TX bind failed:" << bindAddr.toString() << sock->errorString();
            delete sock;
            return false;
        }
        m_udpSocketTx = sock;
    }

    const qint64 sent = m_udpSocketTx->writeDatagram(data, targetAddr, targetPort);
    if (sent != data.size()) {
        m_lastTxError = tr("UDP 发送失败（目标 %1:%2）：%3")
            .arg(targetAddr.toString()).arg(targetPort).arg(m_udpSocketTx->errorString());
        qWarning() << "[NetworkManager] UDP TX write failed:" << m_lastTxError;
        return false;
    }
    return true;
}
