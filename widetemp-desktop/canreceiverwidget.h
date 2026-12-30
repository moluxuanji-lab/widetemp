#ifndef CANRECEIVERWIDGET_H
#define CANRECEIVERWIDGET_H

#include <QWidget>
#include "devicemodel.h"
#include "maincontroller.h"

class QLabel;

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
    void setDetectorCount(int count);
    void updateUi(const CanMonitorSnapshot &snapshot);
    void initCanStatusUi();

private slots:
    void on_pushButton_startMonitor_clicked();

    void onCanListenError(const QString &reason);
    void onCanRouteChanged();
    void onCanStopped();

private:
    void syncMonitorButtons();
    void updateEmptyHint();
    void updateRows();
    int m_installed = 0;
    int m_reported = 0;
    int m_visibleRows = 8;
    QLabel *m_detectorTitle = nullptr;
    QLabel *m_emptyHint = nullptr;
    int m_headerHeight = 0;
    int m_scrollSpace = 0;
    int m_rowStride = 0;
    QList<QList<QWidget *>> m_rows;

    Ui::canreceiverwidget *ui;
    MainController &m_controller;
    bool m_monitoring = false;//标志是否正在监控

};

#endif // CANRECEIVERWIDGET_H
