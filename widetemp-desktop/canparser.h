// canparser.h
#ifndef CANPARSER_H
#define CANPARSER_H

#include <QObject>
#include "devicemodel.h"

class CanParser : public QObject {
    Q_OBJECT
public:
    explicit CanParser(QObject* parent = nullptr);

    bool parse18FF301D(const QByteArray& udpPayload, CanProbePacket& out);

signals:
    void signalCanProbePacket(const CanProbePacket& pkt);
};

#endif
