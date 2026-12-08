#include "etherconfigwidget.h"
#include "ui_etherconfigwidget.h"

#include <QDateTime>
#include <QFormLayout>
#include <QHBoxLayout>
#include "fluentui.h"
#include <QHostAddress>
#include <QNetworkProxy>

static QString toHexSpaced(const QByteArray &ba)
{
    QString s;
    for (int i = 0; i < ba.size(); ++i) {
        s += QString("%1 ").arg((quint8)ba[i], 2, 16, QChar('0')).toUpper();
    }
    return s.trimmed();
}

etherconfigwidget::etherconfigwidget(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::etherconfigwidget),
    m_sock(new QTcpSocket(this))
{
    ui->setupUi(this);
    auto *page=new QVBoxLayout(this);
    page->setContentsMargins(24,20,24,24);
    page->setSpacing(12);
    page->addWidget(FluentUI::title(tr("控制器配置"),"page",this));
    auto *config=FluentUI::card(tr("连接与配置"),this);
    auto *form=new QFormLayout;
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    ui->label->setText(tr("服务器 IP")); ui->label->setBuddy(ui->lineEditIp);
    ui->label_2->setText(tr("服务器端口")); ui->label_2->setBuddy(ui->spinBoxPort);
    ui->label_3->setText(tr("BMS IP")); ui->label_3->setBuddy(ui->cmbBMSip);
    for(auto *field : {static_cast<QWidget *>(ui->lineEditIp),
                       static_cast<QWidget *>(ui->spinBoxPort),static_cast<QWidget *>(ui->cmbBMSip)})
        field->setMaximumWidth(260);
    form->addRow(ui->label,ui->lineEditIp);
    form->addRow(ui->label_2,ui->spinBoxPort);
    form->addRow(ui->label_3,ui->cmbBMSip);
    config->addLayout(form);
    auto *buttons=new QHBoxLayout;
    buttons->addWidget(ui->btnConnect); buttons->addWidget(ui->btnSendAll);
    buttons->addStretch();
    config->addLayout(buttons);
    config->addWidget(ui->checkAutoOnStart);
    page->addWidget(config->parentWidget());
    auto *log=FluentUI::card(tr("通信日志"),this);
    log->addWidget(ui->btnClearLog,0,Qt::AlignRight);
    ui->textEditLog->setMinimumHeight(100);
    ui->textEditLog->setMaximumHeight(260);
    log->addWidget(ui->textEditLog);
    page->addWidget(log->parentWidget());
    page->addStretch();
    ui->checkAutoOnStart->setChecked(false);
    ui->checkAutoOnStart->setEnabled(false);

    QFont f = ui->textEditLog->font();
    f.setBold(true);
    ui->textEditLog->setFont(f);

    ui->lineEditIp->setText("192.168.60.100");
    ui->spinBoxPort->setRange(1, 65535);
    ui->spinBoxPort->setValue(22080);
    ui->textEditLog->setReadOnly(true);
    ui->checkAutoOnStart->setChecked(true);
    ui->cmbBMSip->clear();
    ui->cmbBMSip->addItems({
        "192.168.60.11",
        "192.168.60.12",
        "192.168.60.31",
        "192.168.60.32"
    });
    ui->cmbBMSip->setCurrentText("192.168.60.11"); // 默认值

    connect(m_sock, &QTcpSocket::connected, this, &etherconfigwidget::onSocketConnected);
    connect(m_sock, &QTcpSocket::disconnected, this, &etherconfigwidget::onSocketDisconnected);
    connect(m_sock, &QTcpSocket::readyRead, this, &etherconfigwidget::onSocketReadyRead);
    connect(m_sock, &QTcpSocket::errorOccurred, this, &etherconfigwidget::onSocketErrorOccurred);

    m_stepTimer.setSingleShot(true);
    connect(&m_stepTimer, &QTimer::timeout, this, &etherconfigwidget::sendNextInSequence);
}

etherconfigwidget::~etherconfigwidget()
{
    delete ui;
}

void etherconfigwidget::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
}

void etherconfigwidget::startAutoOnAppStart()
{
    if (!ui->checkAutoOnStart->isChecked()) {
        logLine("已禁用“启动自动执行”（复选框未勾选）。");
        return;
    }

    logLine("启动自动执行：连接并发送配置序列。");
    connectToServer();

    if (m_sock->state() == QAbstractSocket::ConnectedState) {
        startSequence(true);
    }
}

void etherconfigwidget::logLine(const QString &s)
{
    const QString ts = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz");
    ui->textEditLog->append(QString("[%1] %2").arg(ts, s));
}

void etherconfigwidget::logLineBlue(const QString &s)
{
    const QString ts = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz");
    const QString html = QString("[%1] <span style=\"color:#0078D7;\">%2</span>")
                             .arg(ts, s.toHtmlEscaped());
    ui->textEditLog->append(html);
}

void etherconfigwidget::connectToServer()
{
    const QString ip = ui->lineEditIp->text().trimmed();
    const quint16 port = (quint16)ui->spinBoxPort->value();

    if (m_sock->state() == QAbstractSocket::ConnectedState ||
        m_sock->state() == QAbstractSocket::ConnectingState) {
        logLine("已连接或正在连接中。");
        return;
    }

    logLine(QString("正在连接到 %1:%2 ...").arg(ip).arg(port));
    m_sock->connectToHost(QHostAddress(ip), port);
}

void etherconfigwidget::disconnectFromServer()
{
    if (m_sock->state() == QAbstractSocket::ConnectedState) {
        logLine("正在断开连接...");
        m_sock->disconnectFromHost();
    } else {
        m_sock->abort();
        logLine("未处于连接状态，已中止套接字。");
    }
}

void etherconfigwidget::on_btnConnect_clicked()
{
    if (m_sock->state() == QAbstractSocket::ConnectedState) {
        disconnectFromServer();
    } else {
        connectToServer();
    }
}

void etherconfigwidget::on_btnSendAll_clicked()
{
    startSequence(false);
}

void etherconfigwidget::on_btnClearLog_clicked()
{
    ui->textEditLog->clear();
}

void etherconfigwidget::onSocketConnected()
{
    logLine("TCP 已连接。");
    ui->btnConnect->setText("Disconnect");

    if (ui->checkAutoOnStart->isChecked()) {
        startSequence(true);
    }
}

void etherconfigwidget::onSocketDisconnected()
{
    logLine("TCP 已断开。");
    ui->btnConnect->setText("Connect");
    m_rxBuffer.clear();
    m_lastSent.clear();
    m_stepTimer.stop();
}

void etherconfigwidget::onSocketErrorOccurred(QAbstractSocket::SocketError)
{
    logLine(QString("套接字错误：%1").arg(m_sock->errorString()));
}

void etherconfigwidget::onSocketReadyRead()
{
    m_rxBuffer += m_sock->readAll();

    // 固定 13 字节一帧
    const int kFrameLen = 13;

    while (m_rxBuffer.size() >= kFrameLen) {
        const QByteArray frame = m_rxBuffer.left(kFrameLen);
        m_rxBuffer.remove(0, kFrameLen);

        logLine(QString("接收 RX：%1").arg(toHexSpaced(frame)));

        //只有 step0/1 才需要回显 ACK 推进；step2(reboot)不等回显
        //step0/1/2 都需要回显 ACK 才推进；推进后等待 3 秒再发送下一步
        if (m_sequenceIndex == 0 || m_sequenceIndex == 1 || m_sequenceIndex == 2) {
            if (!m_lastSent.isEmpty() && frame == m_lastSent) {
                logLine("应答 ACK：回显与上次发送一致 => 成功，进入下一步。");
                m_sequenceIndex++; // 推进到下一条（下一条由定时器触发发送）
                if (m_sequenceIndex <= 2) {
                    logLine(QString("等待 3 秒后发送 step%1 ...").arg(m_sequenceIndex));
                    m_stepTimer.start(200);   // 3秒后 sendNextInSequence()
                } else {
                    logLine("发送序列完成。");
                }
            } else {
                logLine("应答 ACK：回显与上次发送不一致（忽略该帧）。");
            }
        } else {
            logLine("收到数据（当前步骤不需要 ACK）。");
        }
    }
}

QHostAddress etherconfigwidget::selectedBmsIp() const
{
    const QString ipStr = ui->cmbBMSip->currentText().trimmed();
    return QHostAddress(ipStr);
}

QByteArray etherconfigwidget::cmdSetCan1TargetIp(const QHostAddress &ip) const
{
    QByteArray cmd = QByteArray::fromHex("100000080102050100");
    const quint32 v = ip.toIPv4Address();
    if (v == 0) {
        cmd += QByteArray::fromHex("C0A83E10"); // 192.168.62.16
        return cmd;
    }

    cmd.append(char((v >> 24) & 0xFF));
    cmd.append(char((v >> 16) & 0xFF));
    cmd.append(char((v >>  8) & 0xFF));
    cmd.append(char((v >>  0) & 0xFF));
    return cmd;
}
QByteArray etherconfigwidget::cmdSaveToEeprom() const
{
    //10 00 00 08 01 03 01 00 00 00 00 00 00
    return QByteArray::fromHex("10000008010301000000000000");
}

QByteArray etherconfigwidget::cmdReboot() const
{
    //10 00 00 08 01 03 02 00 00 00 00 00 00
    return QByteArray::fromHex("10000008010302000000000000");
}

void etherconfigwidget::startSequence(bool autoTriggered)
{
    if (m_sock->state() != QAbstractSocket::ConnectedState) {
        logLine("尚未连接，请先连接。");
        connectToServer();
        return;
    }
    m_stepTimer.stop();
    m_rxBuffer.clear();
    m_sequenceAuto = autoTriggered;
    m_sequenceIndex = 0;
    logLine(QString("%1：开始发送配置序列（按回显 ACK 推进）。")
                .arg(autoTriggered ? "自动" : "手动"));
    sendNextInSequence(); // 发送 step0
}

void etherconfigwidget::sendNextInSequence()
{
    if (m_sock->state() != QAbstractSocket::ConnectedState) {
        logLine("发送序列已停止：套接字未连接。");
        return;
    }
    QByteArray cmd;
    QString desc;
    if (m_sequenceIndex == 0) {
        const QHostAddress ip = selectedBmsIp();
        cmd = cmdSetCan1TargetIp(ip);

        desc = QString("1）设置 CAN1 目标主机 IP = %1（等待回显 ACK）")
                   .arg(ip.toString());
    } else if (m_sequenceIndex == 1) {
        cmd = cmdSaveToEeprom();
        desc = "2）保存参数到 EEPROM（等待回显 ACK）";
    } else if (m_sequenceIndex == 2) {
        cmd = cmdReboot();
        desc = "3）重启（等待 6 秒后设备重启生效）";
    } else {
        logLine("发送序列完成。");
        return;
    }

    m_lastSent = cmd;
    const qint64 n = m_sock->write(cmd);
    m_sock->flush();

    logLine(QString("发送 TX：%1 字节：%2").arg(n).arg(toHexSpaced(cmd)));
    logLineBlue(desc);
    //reboot：不等回显，直接等待3秒然后结束
    if (m_sequenceIndex == 2) {
        logLine("等待 3 秒以完成重启...");
        m_sequenceIndex = 3;          // 标记结束
        m_stepTimer.start(3100);      // 3秒后 timeout 会再次调用 sendNextInSequence() 输出“完成”
        return;
    }
    // step0/1：不在这里 ++，必须等回显 ACK 才推进
}
