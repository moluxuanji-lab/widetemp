#ifndef DEVICEMODEL_H
#define DEVICEMODEL_H

#include <QtGlobal>

struct CanProbePacket {
    quint8 probeIndex;             // 1-8
    quint8 sysAlarmState1;         // Byte0 bit7-6
    bool agentLeak;                // Byte0 bit5
    bool diverterValve;            // Byte0 bit4
    bool tempSensorFaultCommon;    // Byte0 bit3
    bool coSensorFaultCommon;      // Byte0 bit2
    bool smokeSensorFaultCommon;   // Byte0 bit1

    quint8 sysAlarmState2;         // Byte1 bit7-6
    bool probeOfflineCommon;       // Byte1 bit5
    bool valveStartedCommon;       // Byte1 bit2

    quint8 tempRaw;                // Byte2
    quint8 coRaw;                  // Byte3
    float swVersion;               // Byte4 *0.1
    quint8 heartbeat;              // Byte5

    // Byte7
    bool probeFire[8];
    bool probeOffline[8];
    bool probeTempFault[8];
    bool probeCoFault[8];
    bool probeSmokeFault[8];
    bool probeNoSample[8];
    bool bmsOffline;
    quint8 tempRawByProbe[8];
    quint8 coRawByProbe[8];
};

#endif // DEVICEMODEL_H
