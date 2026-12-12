#include "canreceiver.h"
#include "configmanager.h"

namespace {
bool sameCommon(const CanProbePacket &a, const CanProbePacket &b)
{
    return a.sysAlarmState1 == b.sysAlarmState1 && a.sysAlarmState2 == b.sysAlarmState2 &&
           a.agentLeak == b.agentLeak && a.diverterValve == b.diverterValve &&
           a.tempSensorFaultCommon == b.tempSensorFaultCommon &&
           a.coSensorFaultCommon == b.coSensorFaultCommon &&
           a.smokeSensorFaultCommon == b.smokeSensorFaultCommon &&
           a.probeOfflineCommon == b.probeOfflineCommon &&
           a.valveStartedCommon == b.valveStartedCommon && a.bmsOffline == b.bmsOffline;
}
}

CanReceiver::CanReceiver(QObject *parent) : QObject(parent)
{
    m_clock.start();
    m_canTimeoutSec = ConfigManager::instance()->canTimeoutSec();
    connect(&m_canTimer, &QTimer::timeout, this, &CanReceiver::checkCanLink);
    m_canTimer.setSingleShot(true);
    m_canTimer.setTimerType(Qt::PreciseTimer);
}

void CanReceiver::handleCanUdp(const QByteArray &data, const QString &senderIp)
{
    CanProbePacket pkt{};
    if (m_parser.parse18FF301D(data, pkt))
        updateFromPacket(pkt, senderIp);
}

void CanReceiver::resetSession()
{
    m_canTimer.stop();
    m_received = m_expired = 0;
    m_sourceIp.clear();
    m_latest = 0;
    for (int i = 0; i < 8; ++i) {
        m_lastSeen[i] = 0;
        m_probePackets[i] = {};
    }
}

qint64 CanReceiver::probeLifetimeMs() const
{
    // BMS sends one of eight probes every 200 ms. Allow one rotation and
    // two frame intervals of jitter. This does NOT extend the link timeout.
    constexpr qint64 rotationWithSlack = (8 + 2) * 200;
    return qMax(qint64(m_canTimeoutSec) * 1000, rotationWithSlack);
}

void CanReceiver::scheduleExpiry(qint64 now)
{
    if (!m_received)
        return;
    qint64 deadline = m_lastSeen[m_latest] + qint64(m_canTimeoutSec) * 1000;
    for (int i = 0; i < 8; ++i) {
        if (m_received & (1u << i))
            deadline = qMin(deadline, m_lastSeen[i] + probeLifetimeMs());
    }
    m_canTimer.start(int(qMax(qint64(1), deadline - now)));
}

void CanReceiver::expireProbes(qint64 now)
{
    if (m_received && now - m_lastSeen[m_latest] >= qint64(m_canTimeoutSec) * 1000) {
        resetSession();
        emit signalCanOffline();
        return;
    }
    for (int i = 0; i < 8; ++i) {
        const quint8 bit = quint8(1u << i);
        if ((m_received & bit) && now - m_lastSeen[i] >= probeLifetimeMs()) {
            m_received &= ~bit;
            m_expired |= bit;
            m_probePackets[i] = {};
        }
    }
}

void CanReceiver::checkCanLink()
{
    const quint8 before = m_received;
    const qint64 now = elapsedMs();
    expireProbes(now);
    scheduleExpiry(now);
    if (m_received && before != m_received)
        publishSnapshot();
}

void CanReceiver::updateFromPacket(const CanProbePacket &pkt, const QString &senderIp)
{
    const int i = int(pkt.probeIndex) - 1;
    if (i < 0 || i >= 8)
        return;
    if (senderIp != m_sourceIp)
        resetSession();
    const qint64 now = elapsedMs();
    expireProbes(now); // Data may arrive before a delayed timer callback.
    const bool wasOffline = !m_received;
    if (wasOffline)
        m_expired = 0;
    m_sourceIp = senderIp;
    m_latest = i;
    m_probePackets[i] = pkt;
    m_lastSeen[i] = now;
    const quint8 bit = quint8(1u << i);
    m_received |= bit;
    m_expired &= ~bit;
    scheduleExpiry(now);
    if (wasOffline)
        emit signalCanOnline();
    emit signalCanHeartbeat(pkt.heartbeat, senderIp);
    publishSnapshot();
}

void CanReceiver::publishSnapshot()
{
    // Only combine fresh frames from this source. A raw zero is a real value,
    // not a marker for a missing frame.
    CanProbePacket view{};
    const auto &latest = m_probePackets[m_latest];
    view.heartbeat = latest.heartbeat;
    view.swVersion = latest.swVersion;
    bool confirmed = m_received == 0xff;
    for (int i = 0; i < 8; ++i) {
        if (!(m_received & (1u << i)))
            continue;
        const auto &p = m_probePackets[i];
        confirmed = confirmed && sameCommon(latest, p);
        view.tempRawByProbe[i] = p.tempRaw;
        view.coRawByProbe[i] = p.coRaw;
        view.probeFire[i] = p.probeFire[i];
        view.probeOffline[i] = p.probeOffline[i];
        view.probeTempFault[i] = p.probeTempFault[i];
        view.probeCoFault[i] = p.probeCoFault[i];
        view.probeSmokeFault[i] = p.probeSmokeFault[i];

        // Keep expressly reported warnings visible as unconfirmed while the
        // common fields are incomplete or disagree. Never infer a normal state.
        if (p.sysAlarmState1 == 1)
            view.sysAlarmState1 = 1;
        if (p.sysAlarmState2 == 2 || (p.sysAlarmState2 == 1 && view.sysAlarmState2 == 0))
            view.sysAlarmState2 = p.sysAlarmState2;
        view.agentLeak |= p.agentLeak;
        view.diverterValve |= p.diverterValve;
        view.tempSensorFaultCommon |= p.tempSensorFaultCommon;
        view.coSensorFaultCommon |= p.coSensorFaultCommon;
        view.smokeSensorFaultCommon |= p.smokeSensorFaultCommon;
        view.probeOfflineCommon |= p.probeOfflineCommon;
        view.valveStartedCommon |= p.valveStartedCommon;
        view.bmsOffline |= p.bmsOffline;
    }
    if (confirmed) {
        view.sysAlarmState1 = latest.sysAlarmState1;
        view.sysAlarmState2 = latest.sysAlarmState2;
    }
    emit signalUpdateCanUi(view, m_sourceIp, m_received, m_expired, confirmed);
}
