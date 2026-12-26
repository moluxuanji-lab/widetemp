#ifndef CANSENDERWIDGET_H
#define CANSENDERWIDGET_H

#include <QWidget>
#include <QTimer>
#include <QDateTime>
#include "cansender.h"

class QCheckBox;
class QComboBox;
class QPushButton;

namespace Ui {
class cansenderwidget;
}

class cansenderwidget : public QWidget
{
    Q_OBJECT

public:
    explicit cansenderwidget(QWidget *parent = nullptr);
    ~cansenderwidget();
    void setSender(CanSender *sender);

signals:
    void sendingChanged(bool active);

private slots:
    void on_btnStartSend_clicked();
    void on_btnstopsend_clicked();

private:
    void syncControls();
    void sendTick();

    Ui::cansenderwidget *ui;
    CanSender *m_sender = nullptr;
    QTimer *m_sendTimer = nullptr;
    bool m_sendTempFirst = true;
    QString pendingText;
    bool m_sending = false;
    QCheckBox *m_chkEnableSimulation = nullptr;
    QCheckBox *m_chkAllowHighTemp = nullptr;
};

#endif // CANSENDERWIDGET_H
