#ifndef CANSENDERWIDGET_H
#define CANSENDERWIDGET_H

#include <QWidget>
#include <QTimer>
#include <QDateTime>
#include "cansender.h"

namespace Ui {
class cansenderwidget;
}

class cansenderwidget : public QWidget
{
    Q_OBJECT

public:
    explicit cansenderwidget(QWidget *parent = nullptr);
    ~cansenderwidget();
    void setSender(CanSender* sender) { m_sender = sender; }

private slots:
    void on_btnStartSend_clicked();
    void on_btnstopsend_clicked();

private:
    Ui::cansenderwidget *ui;
    CanSender* m_sender = nullptr;
    QTimer* m_sendTimer = nullptr;
    bool m_sendTempFirst = true;
    QTimer* m_animTimer = nullptr;
    int m_animFrame = 0;
};

#endif // CANSENDERWIDGET_H
