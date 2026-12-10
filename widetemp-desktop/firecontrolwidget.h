#ifndef FIRECONTROLWIDGET_H
#define FIRECONTROLWIDGET_H

#include <QWidget>
#include <QTimer>

class FireControlSender;

namespace Ui {
class firecontrolwidget;
}

class firecontrolwidget : public QWidget
{
    Q_OBJECT

public:
    explicit firecontrolwidget(QWidget *parent = nullptr);
    ~firecontrolwidget();
    void setSender(FireControlSender* sender);

private slots:
    void on_btnSendOnce_clicked();
    void on_btnStartSending_clicked();
    void on_btnStopSending_clicked();

private:
    Ui::firecontrolwidget *ui;
    FireControlSender* m_sender;
    QTimer* m_timer;
    quint8 collectBatteryFireMask();
    quint8 collectProbeIsolationMask();
    quint8 collectBatteryResetMask();
};

#endif // FIRECONTROLWIDGET_H
