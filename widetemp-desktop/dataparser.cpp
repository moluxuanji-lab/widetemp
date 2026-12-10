#include "dataparser.h"
#include <QDebug>

DataParser::DataParser(QObject* parent)
    : QObject(parent)
{
}

bool DataParser::parsePacket(const QByteArray& data, DeviceStatus& outStatus)
{
    if (data.size() != 320) {
        qWarning() << "数据包长度错误，应为320字节，实际" << data.size();
        return false;
    }
    outStatus.rawData = data;
    const quint8* buf = reinterpret_cast<const quint8*>(data.constData());
    bool littleEndian = ConfigManager::instance()->isLittleEndian();

    bool headerOK = (buf[0] == 0xAA && buf[1] == 0xAA);
    quint16 lenField = littleEndian ? (buf[2] | (buf[3] << 8))
                                    : ((buf[2] << 8) | buf[3]);
    bool lenOK = (lenField == 320);
    bool idOK = (buf[4] == 0x02 && buf[5] == 0x03);
    quint32 sum = 0;
    for (int i = 0; i < 318; ++i)
        sum += buf[i];

    quint16 calcSum = sum & 0xFFFF;
    quint16 pktSum = littleEndian
                         ? (buf[318] | (buf[319] << 8))
                         : ((buf[318] << 8) | buf[319]);

    bool checksumOK = (calcSum == pktSum);
    outStatus.headerValid = headerOK && lenOK && idOK;
    outStatus.checksumValid = checksumOK;
    if (!outStatus.headerValid || !outStatus.checksumValid) {
        qWarning() << "[parsePacket] 校验失败!"
                   << "headerOK=" << headerOK
                   << "lenOK=" << lenOK
                   << "idOK=" << idOK
                   << "checksumOK=" << checksumOK;
        return false;                 // 任何一项失败直接返回
    }

    auto readUInt16 = [&](int index){
        if (littleEndian)
            return quint16(buf[index] | (buf[index+1] << 8));
        else
            return quint16((buf[index] << 8) | buf[index+1]);
    };

    outStatus.heartbeat = readUInt16(6);
    outStatus.speed10x = buf[8];
    outStatus.batteryCabinetNo = buf[10];
    outStatus.manufacturerCode = buf[11];

    outStatus.probes.clear();
    for (int i = 0; i < 32; ++i) {
        quint8 value = buf[12 + i];
        ProbeStatus ps;
        ps.status = (value >> 4) & 0x0F;
        ps.type   = value & 0x0F;
        outStatus.probes.append(ps);
    }

    quint8 f44 = buf[44];
    outStatus.alarmLevel2   = f44 & 0x80;
    outStatus.alarmLevel1   = f44 & 0x40;
    outStatus.bmsTimeout    = f44 & 0x08;
    outStatus.storageFault  = f44 & 0x04;
    outStatus.busShort      = f44 & 0x02;
    outStatus.busOpen       = f44 & 0x01;

    quint8 f45 = buf[45];
    outStatus.pressureSensorFault   = f45 & 0x10;
    outStatus.sprayStateFault       = f45 & 0x08;  // bit3
    outStatus.tankPressureAbnormal  = f45 & 0x04;  // bit2
    outStatus.agentSprayed          = f45 & 0x02;  // bit1
    outStatus.valveStarted          = f45 & 0x01;  // bit0
    outStatus.pressureValue = buf[46] / 10.0f;
    quint16 verN = readUInt16(49);   // 例如 50101
    int major = verN / 100;
    int minor = (verN / 10) % 10;
    int patch = verN % 10;
    outStatus.versionText = QString("%1.%2.%3").arg(major).arg(minor).arg(patch);
    char ch = char(buf[51]);
    outStatus.versionChar = (ch >= 'A' && ch <= 'Z') ? QString(QChar(ch)) : QString();
    outStatus.probeData.clear();
    int base = 55;
    for (int i = 0; i < 32; ++i) {
        int offset = base + i * 8;
        if (offset + 7 >= data.size())
            break;

        ProbeData p;
        p.diverterValve = buf[offset];
        p.bmsTemp  = buf[offset + 1];
        p.temp     = buf[offset + 2];
        p.smoke    = buf[offset + 3];
        p.coLevel  = buf[offset + 4];
        p.reserve5 = buf[offset + 5];
        outStatus.probeData.append(p);
    }

    outStatus.timestamp = QDateTime::currentDateTime();
    return true;
}
