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
    explicit canreceiverwidget(MainController &controller, QWidget *parent = nullptr);
    ~canreceiverwidget();

public slots:
    void updateUi(const CanMonitorSnapshot &snapshot);
    void initCanStatusUi();

private slots:
    void on_pushButton_startMonitor_clicked();

    void onCanListenError(const QString &reason);
    void onCanRouteChanged();
    void onCanStopped();

private:
    void syncMonitorButtons();

    Ui::canreceiverwidget *ui;
    MainController &m_controller;
    bool m_monitoring = false;//标志是否正在监控

};

#endif // CANRECEIVERWIDGET_H
