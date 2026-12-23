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

    void setAckTimeoutMs(int timeoutMs);
    int ackTimeoutMs() const { return m_ackTimeoutMs; }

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
    void onAckTimeout();

private:
    void logLine(const QString &s);
    void logLineBlue(const QString &s);
    void logLineError(const QString &s);
    void connectToServer();
    void disconnectFromServer();
    void syncButtons();
    void abortSequence(const QString &reason);

    QByteArray cmdSetCan1TargetIp(const QHostAddress &ip) const;
    QHostAddress selectedBmsIp() const;
    QByteArray cmdSaveToEeprom() const;
    QByteArray cmdReboot() const;

    void startSequence();

private:
    Ui::etherconfigwidget *ui;
    QTcpSocket *m_sock = nullptr;

    bool m_sequenceActive = false;
    int m_sequenceIndex = 0;
    int m_ackTimeoutMs = 3000;

    QByteArray m_lastSent;
    QTimer m_stepTimer;
    QTimer m_ackTimer;
    QByteArray m_rxBuffer;
};

#endif // ETHERCONFIGWIDGET_H
