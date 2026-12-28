#include "canparser.h"
#include <QDebug>

CanParser::CanParser(QObject *parent) : QObject(parent) {}

bool CanParser::parse18FF301D(const QByteArray &payload, CanProbePacket &out) {
    if (payload.size()!=8) return false;
    const auto *d=reinterpret_cast<const quint8 *>(payload.constData());
    out.probeIndex = d[0];
    if (out.probeIndex < 1 || out.probeIndex > 8)
        return false;

    quint8 b0 = d[1];
    quint8 b1 = d[2];
    quint8 b2 = d[3];
    quint8 b3 = d[4];
    quint8 b4 = d[5];
    quint8 b5 = d[6];
    quint8 b6 = d[7];

    //公共状态解析
    out.sysAlarmState1         = (b0 >> 6) & 0x03;
    out.agentLeak              = b0 & 0x20;
    out.diverterValve          = b0 & 0x10;
    out.tempSensorFaultCommon  = b0 & 0x08;
    out.coSensorFaultCommon    = b0 & 0x04;
    out.smokeSensorFaultCommon = b0 & 0x02;

    out.sysAlarmState2         = (b1 >> 6) & 0x03;
    out.probeOfflineCommon     = b1 & 0x20;
    out.valveStartedCommon     = b1 & 0x04;

    out.tempRaw    = b2;
    out.coRaw      = b3;
    out.swVersion  = b4 * 0.1f;
    out.heartbeat  = b5;

    //按探头序号更新对应位
    int idx = out.probeIndex - 1;
    out.probeFire[idx]       = (b6 & 0x20) != 0;
    out.probeOffline[idx]    = (b6 & 0x10) != 0;
    out.probeTempFault[idx]  = (b6 & 0x08) != 0;
    out.probeCoFault[idx]    = (b6 & 0x04) != 0;
    out.probeSmokeFault[idx] = (b6 & 0x02) != 0;
    out.probeNoSample[idx]   = (b6 & 0x40) != 0;
    out.bmsOffline = (b6 & 0x01) != 0;

    return true;
}
