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

    bool startListeningFire(const QHostAddress& bindAddr, quint16 port);
    bool startListeningCan(const QHostAddress& bindAddr, quint16 port);
    void stopListeningFire();
    void stopListeningCan();

    bool isListeningFire() const { return m_isListeningFire; }
    bool isListeningCan() const { return m_isListeningCan; }

    bool sendUdp(const QByteArray &data, const QHostAddress &targetAddr, quint16 targetPort);

signals:
    void signalRawDataReceived(const QByteArray &data, const QHostAddress &sender);
    void signalCanUdpReceived(const QByteArray &data, const QHostAddress &sender);

private slots:
    void onFireReadyRead();
    void onCanReadyRead();

private:
    QUdpSocket *m_udpSocketFire = nullptr; //灭火控制器
    QUdpSocket *m_udpSocketCan  = nullptr; //MCU→BMS
    bool m_isListeningFire = false;
    bool m_isListeningCan  = false;
    QHostAddress findPreferredIPv4();
    QUdpSocket* m_udpSocketTx = nullptr;
};

#endif // NETWORKMANAGER_H
