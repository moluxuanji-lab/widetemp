#ifndef FIRECONTROLSENDER_H
#define FIRECONTROLSENDER_H

#include <QObject>
#include <QHostAddress>
#include <QUdpSocket>

class NetworkManager;

class FireControlSender : public QObject {
    Q_OBJECT
public:
    explicit FireControlSender(NetworkManager* nm, QObject* parent = nullptr);
    void setBatteryFireMask(quint8 mask);
    void setProbeIsolationMask(quint8 mask);
    void setBatteryResetMask(quint8 mask);
    void setHeartbeat(quint16 hb);
    void sendPacket();

private:
    NetworkManager* m_nm;
    QHostAddress m_targetAddr;
    quint16 m_targetPort;
    bool m_littleEndian;
    quint16 m_heartbeat;
    quint8 m_fireMask;
    quint8 m_probeMask;
    quint8 m_resetMask;
    QUdpSocket m_socket;
};

#endif
