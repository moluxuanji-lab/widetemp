#ifndef CANRECEIVER_H
#define CANRECEIVER_H

#include <QObject>
#include <QDateTime>
#include "canparser.h"
#include <QTimer>

class CanReceiver : public QObject {
    Q_OBJECT
public:
    explicit CanReceiver(QObject* parent = nullptr);
    void handleCanUdp(const QByteArray& data,const QString& senderIp);
    void handleUdp(const QByteArray& payload)
    { handleCanUdp(payload, QString()); }

    void updateFromPacket(const CanProbePacket& pkt,
                          const QString& senderIp);
signals:
    void signalUpdateCanUi(const CanProbePacket& pkt,
                           const QString& senderIp);
    void signalCanHeartbeat(quint8 heartbeat,
                            const QString& senderIp);
    //CAN链路在线/离线
    void signalCanCommonPending();
    void signalCanOnline();
    void signalCanOffline();

private slots:
    void onPacketParsed(const CanProbePacket& pkt);
    void checkCanLink();

private:
    CanParser m_parser;
    CanProbePacket m_lastCommon;
    int m_probeCount[8];
    bool m_probeCommonReady = false;
    CanProbePacket m_probePackets[8];

    QTimer m_canTimer;
    QDateTime m_lastCanRecv;
    bool m_canOnline = false;
    int m_canTimeoutSec = 3;

};

#endif
