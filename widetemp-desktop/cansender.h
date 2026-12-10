// cansender.h
#ifndef CANSENDER_H
#define CANSENDER_H

#include <QObject>
#include <QHostAddress>
#include <QTimer>

class NetworkManager;

class CanSender : public QObject {
    Q_OBJECT
public:
    explicit CanSender(NetworkManager* nm, QObject* parent=nullptr);

    void sendTemperature(quint8 tempRaw, quint8 cabinetNo);
    void sendTime(int year, int month, int day, int hour, int minute, int second);

private:
    NetworkManager* m_nm;
    QHostAddress m_targetAddr = QHostAddress("192.168.60.100");
    quint16 m_targetPort = 4001;
};

#endif
