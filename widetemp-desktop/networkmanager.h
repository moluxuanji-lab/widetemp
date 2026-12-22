#ifndef NETWORKMANAGER_H
#define NETWORKMANAGER_H

#include <QObject>
#include <QUdpSocket>
#include <QHostAddress>
#include <QNetworkInterface>

class NetworkManager : public QObject
{
    Q_OBJECT

public:
    explicit NetworkManager(QObject *parent = nullptr);
    ~NetworkManager();

    bool startListeningCan(const QHostAddress& bindAddr, quint16 port);
    void stopListeningCan();

    bool isListeningCan() const { return m_isListeningCan; }

    bool sendUdp(const QByteArray &data, const QHostAddress &targetAddr, quint16 targetPort);

signals:
    void signalCanUdpReceived(const QByteArray &data, const QHostAddress &sender);
    void signalCanListenError(const QString &reason);

private slots:
    void onCanReadyRead();
    void onCanSocketError(QAbstractSocket::SocketError error);

private:
    QUdpSocket *m_udpSocketCan  = nullptr; // MCU→BMS
    bool m_isListeningCan  = false;
    QHostAddress findPreferredIPv4();
    QUdpSocket* m_udpSocketTx = nullptr;
};

#endif // NETWORKMANAGER_H
