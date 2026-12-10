#ifndef DATAPARSER_H
#define DATAPARSER_H

#include <QObject>
#include "devicemodel.h"
#include "configmanager.h"

class DataParser : public QObject
{
    Q_OBJECT
public:
    explicit DataParser(QObject* parent = nullptr);
    bool parsePacket(const QByteArray& data, DeviceStatus& outStatus);

signals:
    void signalDeviceStatusParsed(const DeviceStatus& status);
};

#endif // DATAPARSER_H
