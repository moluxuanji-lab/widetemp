#ifndef DEVICEMODEL_H
#define DEVICEMODEL_H

#include <QString>
#include <QDateTime>
#include <QVector>
#include <QMap>

struct ProbeStatus {
    quint8 status; //探头状态
    quint8 type;   //探头类型
};


struct ProbeData {
    quint8 diverterValve; //分流阀状态，仅预留
    int bmsTemp;          //数据1
    int temp;             //数据2
    int smoke;            //数据3
    int coLevel;          //数据4
    int reserve5;         //数据5(预留)
};
struct DeviceStatus {
    QString deviceName;
    QString ipAddress;
    quint16 port;
    QDateTime timestamp;

    bool headerValid;
    bool checksumValid;  //累加和验证

    quint16 heartbeat;
    quint16 speed10x;
    quint8 batteryCabinetNo;
    quint8 manufacturerCode;

    QVector<ProbeStatus> probes;
    QVector<ProbeData> probeData;
    QString versionText;

    bool alarmLevel2;
    bool alarmLevel1;
    bool bmsTimeout;
    bool storageFault;
    bool busShort;
    bool busOpen;
    bool pressureSensorFault;
    bool sprayStateFault;
    bool tankPressureAbnormal;
    bool agentSprayed;
    bool valveStarted;

    //压力值
    float pressureValue;
    //软件版本
    float versionNumber;
    QString versionChar;
    //原始包
    QByteArray rawData;
};



struct CanProbePacket {
    quint8 probeIndex;// 1-8
    quint8 sysAlarmState1;         //Byte0 bit7-6
    bool agentLeak;                //Byte0 bit5
    bool diverterValve;            //Byte0 bit4
    bool tempSensorFaultCommon;    //Byte0 bit3
    bool coSensorFaultCommon;      //Byte0 bit2
    bool smokeSensorFaultCommon;   //Byte0 bit1

    quint8 sysAlarmState2;         //Byte1 bit7-6
    bool probeOfflineCommon;       // Byte1 bit5
    bool valveStartedCommon;       // Byte1 bit2

    quint8 tempRaw;                //Byte2
    quint8 coRaw;                  //Byte3
    float swVersion;               //Byte4 *0.1
    quint8 heartbeat;              //Byte5

    //Byte7
    bool probeFire[8];
    bool probeOffline[8];
    bool probeTempFault[8];
    bool probeCoFault[8];
    bool probeSmokeFault[8];
    bool bmsOffline;
    quint8 tempRawByProbe[8];
    quint8 coRawByProbe[8];
};


#endif // DEVICEMODEL_H
