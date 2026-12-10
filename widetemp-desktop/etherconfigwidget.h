#ifndef ETHERCONFIGWIDGET_H
#define ETHERCONFIGWIDGET_H

#include <QWidget>
#include <QTcpSocket>
#include <QTimer>

namespace Ui {
class etherconfigwidget;
}

class etherconfigwidget : public QWidget
{
    Q_OBJECT

public:
    explicit etherconfigwidget(QWidget *parent = nullptr);
    ~etherconfigwidget();

protected:
    void showEvent(QShowEvent *e) override;

private slots:
    void on_btnConnect_clicked();
    void on_btnSendAll_clicked();
    void on_btnClearLog_clicked();

    void onSocketConnected();
    void onSocketDisconnected();
    void onSocketReadyRead();
    void onSocketErrorOccurred(QAbstractSocket::SocketError);

    void sendNextInSequence();

public slots:
    void startAutoOnAppStart();

private:
    void logLine(const QString &s);
    void connectToServer();
    void disconnectFromServer();

    QByteArray cmdSetCan1TargetIp(const QHostAddress &ip) const;
    QHostAddress selectedBmsIp() const;
    QByteArray cmdSaveToEeprom() const;
    QByteArray cmdReboot() const;

    void startSequence(bool autoTriggered);
    void logLineBlue(const QString &s);

private:
    Ui::etherconfigwidget *ui;
    QTcpSocket *m_sock = nullptr;

    bool m_firstShow = true;
    bool m_sequenceAuto = false;
    int  m_sequenceIndex = 0;

    QByteArray m_lastSent;
    QTimer m_stepTimer;
    QByteArray m_rxBuffer;
};

#endif // ETHERCONFIGWIDGET_H
