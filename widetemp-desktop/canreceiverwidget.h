#ifndef CANRECEIVERWIDGET_H
#define CANRECEIVERWIDGET_H

#include <QWidget>
#include "devicemodel.h"
#include "maincontroller.h"

namespace Ui {
class canreceiverwidget;
}

class canreceiverwidget : public QWidget
{
    Q_OBJECT

public:
    explicit canreceiverwidget(QWidget *parent = nullptr);
    ~canreceiverwidget();
    void setController(MainController* controller) { m_controller = controller; }

public slots:
    void updateUi(const CanProbePacket& pkt,
                  const QString& senderIp);
    void initCanStatusUi();
    void showCommonPending();
    void updateHeartbeat(quint8 hb, const QString& senderIp);


private slots:
    void on_pushButton_startMonitor_clicked();

    void on_pushButton_stopMonitor_clicked();

private:
    Ui::canreceiverwidget *ui;
    MainController* m_controller = nullptr;
    bool m_monitoring = false;//标志是否正在监控
    bool m_hasConfirmedValues = false;

};

#endif // CANRECEIVERWIDGET_H
