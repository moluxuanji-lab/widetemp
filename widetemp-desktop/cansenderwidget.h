#ifndef CANSENDERWIDGET_H
#define CANSENDERWIDGET_H

#include <QWidget>
#include <QTimer>
#include <QDateTime>
#include "cansender.h"

class QButtonGroup;
class QLineEdit;

namespace Ui {
class cansenderwidget;
}

class cansenderwidget : public QWidget
{
    Q_OBJECT

public:
    explicit cansenderwidget(QWidget *parent = nullptr);
    ~cansenderwidget();
    bool isSending() const { return m_sending; }
    void setSender(CanSender *sender);
    void setAlarmThresholds(int warning, int alarm);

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
    QButtonGroup *presets = nullptr;
    QLineEdit *temperatureEdit = nullptr;
    void applyPreset(int level);
    int selectedTemperature() const;
    quint64 sendRevision = 0;
    int confirmedTemperature = -1;
    bool confirming = false;
};

#endif // CANSENDERWIDGET_H
