#ifndef CANRECEIVER_H
#define CANRECEIVER_H

#include <QObject>
#include <QElapsedTimer>
#include <QTimer>
#include "canparser.h"

struct CanMonitorSnapshot {
    CanProbePacket packet{};
    QString sourceIp;
    quint8 receivedMask = 0;
    quint8 expiredMask = 0;
    bool commonConfirmed = false;

    bool hasProbe(int index) const
    { return index >= 0 && index < 8 && (receivedMask & (1u << index)) != 0; }
    bool isProbeExpired(int index) const
    { return index >= 0 && index < 8 && (expiredMask & (1u << index)) != 0; }
    bool allReceived() const { return receivedMask == 0xff; }
};

class CanReceiver : public QObject {
    Q_OBJECT
public:
    explicit CanReceiver(QObject *parent = nullptr);
    void handleCanUdp(const QByteArray &data, const QString &senderIp);

    void updateFromPacket(const CanProbePacket &pkt, const QString &senderIp);
    void resetSession();

signals:
    void signalUpdateCanUi(const CanMonitorSnapshot &snapshot);
    void signalCanOffline();

protected:
    virtual qint64 elapsedMs() const { return m_clock.elapsed(); }
    int scheduledTimerMs() const { return m_canTimer.isActive() ? m_canTimer.interval() : -1; }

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
