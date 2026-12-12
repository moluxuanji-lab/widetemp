#ifndef CANRECEIVER_H
#define CANRECEIVER_H

#include <QObject>
#include <QElapsedTimer>
#include <QTimer>
#include "canparser.h"

class CanReceiver : public QObject {
    Q_OBJECT
public:
    explicit CanReceiver(QObject *parent = nullptr);
    void handleCanUdp(const QByteArray &data, const QString &senderIp);
    void handleUdp(const QByteArray &payload)
    { handleCanUdp(payload, QString()); }

    void updateFromPacket(const CanProbePacket &pkt, const QString &senderIp);
    void resetSession();

signals:
    void signalUpdateCanUi(const CanProbePacket &pkt, const QString &senderIp,
                           quint8 received, quint8 expired, bool commonConfirmed);
    void signalCanHeartbeat(quint8 heartbeat, const QString &senderIp);
    void signalCanOnline();
    void signalCanOffline();

protected:
    virtual qint64 elapsedMs() const { return m_clock.elapsed(); }

private slots:
    void checkCanLink();

private:
    void expireProbes(qint64 now);
    void scheduleExpiry(qint64 now);
    qint64 probeLifetimeMs() const;
    void publishSnapshot();

    CanParser m_parser;
    CanProbePacket m_probePackets[8]{};
    QElapsedTimer m_clock;
    qint64 m_lastSeen[8]{};
    quint8 m_received = 0;
    quint8 m_expired = 0;
    QString m_sourceIp;
    int m_latest = 0;
    QTimer m_canTimer;
    int m_canTimeoutSec = 3;
};

#endif
