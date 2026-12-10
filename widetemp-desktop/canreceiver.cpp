#include "canreceiver.h"
#include <cstring>
#include <QDebug>
#include <QDateTime>
#include "configmanager.h"

CanReceiver::CanReceiver(QObject* parent)
    : QObject(parent)
{
    memset(&m_lastCommon, 0, sizeof(m_lastCommon));
    memset(m_probePackets, 0, sizeof(m_probePackets));
    memset(m_probeCount, 0, sizeof(m_probeCount));
    connect(&m_parser, &CanParser::signalCanProbePacket,
            this, &CanReceiver::onPacketParsed);
    m_canTimeoutSec = ConfigManager::instance()->canTimeoutSec();
    connect(&m_canTimer, &QTimer::timeout, this, &CanReceiver::checkCanLink);
    m_canTimer.start(1000);
}

void CanReceiver::onPacketParsed(const CanProbePacket& pkt)
{
    Q_UNUSED(pkt)
}

void CanReceiver::handleCanUdp(const QByteArray& data,
                               const QString& senderIp)
{
    CanProbePacket pkt;
    if (m_parser.parse18FF301D(data, pkt)) {
        m_lastCanRecv = QDateTime::currentDateTime();
        if (!m_canOnline) {
            m_canOnline = true;
            emit signalCanOnline();
        }
        updateFromPacket(pkt, senderIp);
    }
}

void CanReceiver::checkCanLink()
{
    if (!m_canOnline) return;
    QDateTime now = QDateTime::currentDateTime();
    int elapsed = m_lastCanRecv.isValid()
                      ? m_lastCanRecv.secsTo(now)
                      : (m_canTimeoutSec + 1);
    if (elapsed > m_canTimeoutSec) {
        m_canOnline = false;
        emit signalCanOffline();
    }
}

void CanReceiver::updateFromPacket(const CanProbePacket& pkt,
                                   const QString& senderIp)
{
    m_lastCommon.heartbeat = pkt.heartbeat;
    m_lastCommon.swVersion = pkt.swVersion;
    emit signalCanHeartbeat(pkt.heartbeat, senderIp);

    int idx = pkt.probeIndex - 1;
    if (idx < 0 || idx >= 8) return;
    //保存该探头最新帧
    m_probePackets[idx] = pkt;
    //保存8探头各自温度/CO
    m_lastCommon.tempRawByProbe[idx] = pkt.tempRaw;
    m_lastCommon.coRawByProbe[idx]   = pkt.coRaw;
    //公共故障位汇总
    m_lastCommon.tempSensorFaultCommon = false;
    m_lastCommon.coSensorFaultCommon   = false;
    m_lastCommon.smokeSensorFaultCommon = false;
    m_lastCommon.bmsOffline = false;

    for (int i = 0; i < 8; ++i) {
        if (m_probePackets[i].tempSensorFaultCommon)
            m_lastCommon.tempSensorFaultCommon = true;
        if (m_probePackets[i].coSensorFaultCommon)
            m_lastCommon.coSensorFaultCommon = true;
        if (m_probePackets[i].smokeSensorFaultCommon)
            m_lastCommon.smokeSensorFaultCommon = true;
        if (m_probePackets[i].bmsOffline)
            m_lastCommon.bmsOffline = true;
    }

    //公共字段一致性判断
    bool allMatch = true;
    for (int i = 1; i < 8; ++i) {
        const CanProbePacket& a = m_probePackets[0];
        const CanProbePacket& b = m_probePackets[i];
        if (a.sysAlarmState1         != b.sysAlarmState1)         { allMatch = false; break; }
        if (a.agentLeak              != b.agentLeak)              { allMatch = false; break; }
        if (a.diverterValve          != b.diverterValve)          { allMatch = false; break; }
        if (a.tempSensorFaultCommon  != b.tempSensorFaultCommon)  { allMatch = false; break; }
        if (a.coSensorFaultCommon    != b.coSensorFaultCommon)    { allMatch = false; break; }
        if (a.smokeSensorFaultCommon != b.smokeSensorFaultCommon) { allMatch = false; break; }

        if (a.sysAlarmState2         != b.sysAlarmState2)         { allMatch = false; break; }
        if (a.probeOfflineCommon     != b.probeOfflineCommon)     { allMatch = false; break; }
        if (a.valveStartedCommon     != b.valveStartedCommon)     { allMatch = false; break; }
        if (a.bmsOffline             != b.bmsOffline)             { allMatch = false; break; }
    }

    if (allMatch) {
        m_lastCommon.sysAlarmState1     = m_probePackets[0].sysAlarmState1;
        m_lastCommon.agentLeak          = m_probePackets[0].agentLeak;
        m_lastCommon.diverterValve      = m_probePackets[0].diverterValve;

        m_lastCommon.sysAlarmState2     = m_probePackets[0].sysAlarmState2;
        m_lastCommon.probeOfflineCommon = m_probePackets[0].probeOfflineCommon;
        m_lastCommon.valveStartedCommon = m_probePackets[0].valveStartedCommon;
        for (int i = 0; i < 8; ++i) {
            m_lastCommon.probeFire[i]       = m_probePackets[i].probeFire[i];
            m_lastCommon.probeOffline[i]    = m_probePackets[i].probeOffline[i];
            m_lastCommon.probeTempFault[i]  = m_probePackets[i].probeTempFault[i];
            m_lastCommon.probeCoFault[i]    = m_probePackets[i].probeCoFault[i];
            m_lastCommon.probeSmokeFault[i] = m_probePackets[i].probeSmokeFault[i];
        }
        emit signalUpdateCanUi(m_lastCommon, senderIp);
    } else {
        emit signalCanCommonPending();
    }
}
