#ifndef NETWORKMANAGER_H
#define NETWORKMANAGER_H

#include <QObject>
#include <QUdpSocket>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QVector>

class NetworkManager : public QObject
{
    Q_OBJECT

public:
    struct LocalIpv4Option {
        QString label;
        QString address;
    };

    explicit NetworkManager(QObject *parent = nullptr);
    ~NetworkManager();

    static QVector<LocalIpv4Option> availableIpv4Interfaces();

    bool startListeningCan(const QHostAddress& bindAddr, quint16 port);
    void stopListeningCan();

    bool isListeningCan() const { return m_isListeningCan; }

    void setTxBindAddress(const QHostAddress &addr);
    QHostAddress txBindAddress() const { return m_txBindAddr; }
    QString lastTxError() const { return m_lastTxError; }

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
    QUdpSocket *m_udpSocketTx = nullptr;
    QHostAddress m_txBindAddr;
    QString m_lastTxError;
};

#endif // NETWORKMANAGER_H
