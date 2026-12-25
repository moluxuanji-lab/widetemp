#include "etherconfigwidget.h"
#include "ui_etherconfigwidget.h"
#include "fluentui.h"

#include <QDateTime>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QNetworkProxy>

namespace {
constexpr int kStepDelayMs = 200;
constexpr int kRebootWaitMs = 3000;
constexpr int kFrameLen = 13;

QString toHexSpaced(const QByteArray &ba)
{
    QString s;
    for (int i = 0; i < ba.size(); ++i)
        s += QStringLiteral("%1 ").arg(static_cast<quint8>(ba[i]), 2, 16, QChar('0')).toUpper();
    return s.trimmed();
}
} // namespace

etherconfigwidget::etherconfigwidget(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::etherconfigwidget)
    , m_sock(new QTcpSocket(this))
{
    ui->setupUi(this);
    setMaximumWidth(984);
    auto *page = new QVBoxLayout(this);
    page->setContentsMargins(24, 20, 24, 24);
    page->setSpacing(12);
    page->addWidget(FluentUI::title(tr("网关配置"), "page", this));

    auto *config = FluentUI::card(tr("连接与配置"), this);
    auto *form = new QFormLayout;
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    ui->label->setText(tr("网关 IP"));
    ui->label->setBuddy(ui->lineEditIp);
    ui->label_2->setText(tr("网关端口"));
    ui->label_2->setBuddy(ui->spinBoxPort);
    ui->label_3->setText(tr("目标 BMS IP"));
    ui->label_3->setBuddy(ui->cmbBMSip);
    ui->lineEditIp->setMaximumWidth(260);
    ui->spinBoxPort->setMaximumWidth(160);
    ui->cmbBMSip->setMaximumWidth(260);
    FluentUI::addFormRow(form, ui->label, ui->lineEditIp);
    FluentUI::addFormRow(form, ui->label_2, ui->spinBoxPort);
    FluentUI::addFormRow(form, ui->label_3, ui->cmbBMSip);
    config->addLayout(form);

    auto *buttons = new QHBoxLayout;
    ui->btnConnect->setText(tr("连接"));
    ui->btnConnect->setProperty("primary", true);
    ui->btnSendAll->setText(tr("发送"));
    buttons->addWidget(ui->btnConnect);
    buttons->addWidget(ui->btnSendAll);
    buttons->addStretch();
    config->addLayout(buttons);
    page->addWidget(config->parentWidget());

    auto *log = FluentUI::card(tr("通信日志"), this);
    auto *header = new QHBoxLayout;
    auto *caption = log->itemAt(0)->widget();
    log->removeWidget(caption);
    header->addWidget(caption, 1);
    header->addWidget(ui->btnClearLog);
    log->addLayout(header);
    ui->textEditLog->setAccessibleName(tr("通信日志"));
    ui->textEditLog->setMinimumHeight(120);
    ui->textEditLog->setMaximumHeight(260);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setBold(false);
    mono.setWeight(QFont::Normal);
    ui->textEditLog->setFont(mono);
    ui->textEditLog->setReadOnly(true);
    log->addWidget(ui->textEditLog);
    page->addWidget(log->parentWidget());
    page->addStretch();

    ui->lineEditIp->setText(QStringLiteral("192.168.60.100"));
    ui->spinBoxPort->setRange(1, 65535);
    ui->spinBoxPort->setValue(22080);
    ui->cmbBMSip->clear();
    ui->cmbBMSip->addItems({
        QStringLiteral("192.168.60.11"),
        QStringLiteral("192.168.60.12"),
        QStringLiteral("192.168.60.31"),
        QStringLiteral("192.168.60.32"),
    });
    ui->cmbBMSip->setCurrentText(QStringLiteral("192.168.60.11"));

    connect(m_sock, &QTcpSocket::connected, this, &etherconfigwidget::onSocketConnected);
    connect(m_sock, &QTcpSocket::disconnected, this, &etherconfigwidget::onSocketDisconnected);
    connect(m_sock, &QTcpSocket::readyRead, this, &etherconfigwidget::onSocketReadyRead);
    connect(m_sock, &QTcpSocket::errorOccurred, this, &etherconfigwidget::onSocketErrorOccurred);

    m_stepTimer.setSingleShot(true);
    connect(&m_stepTimer, &QTimer::timeout, this, &etherconfigwidget::sendNextInSequence);

    m_ackTimer.setSingleShot(true);
    connect(&m_ackTimer, &QTimer::timeout, this, &etherconfigwidget::onAckTimeout);

    syncButtons();
}

etherconfigwidget::~etherconfigwidget()
{
    // QTcpSocket may emit disconnected()/errorOccurred() while the child socket
    // is destroyed; detach those callbacks before deleting the UI pointers.
    QObject::disconnect(m_sock, nullptr, this, nullptr);
    m_sock->abort();
    delete ui;
}

void etherconfigwidget::setAckTimeoutMs(int timeoutMs)
{
    if (timeoutMs > 0)
        m_ackTimeoutMs = timeoutMs;
}

void etherconfigwidget::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
}

void etherconfigwidget::syncButtons()
{
    const bool connected = m_sock && m_sock->state() == QAbstractSocket::ConnectedState;
    ui->btnConnect->setText(connected ? tr("断开") : tr("连接"));
    ui->btnSendAll->setEnabled(connected && !m_sequenceActive);
}

void etherconfigwidget::logLine(const QString &s)
{
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    const QString html = QStringLiteral("[%1] %2").arg(ts, s.toHtmlEscaped());
    ui->textEditLog->append(html);
}

void etherconfigwidget::logLineBlue(const QString &s)
{
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    const QString html = QStringLiteral("[%1] <b>%2</b>").arg(ts, s.toHtmlEscaped());
    ui->textEditLog->append(html);
}

void etherconfigwidget::logLineError(const QString &s)
{
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    const QString html = QStringLiteral("[%1] <b>⚠ %2</b>").arg(ts, s.toHtmlEscaped());
    ui->textEditLog->append(html);
}

void etherconfigwidget::abortSequence(const QString &reason)
{
    m_stepTimer.stop();
    m_ackTimer.stop();
    m_lastSent.clear();
    m_sequenceActive = false;
    logLineError(reason);
    syncButtons();
}

void etherconfigwidget::connectToServer()
{
    const QString ip = ui->lineEditIp->text().trimmed();
    const QHostAddress addr(ip);
    if (addr.protocol() != QAbstractSocket::IPv4Protocol) {
        logLineError(tr("网关 IP 无效：%1。请输入 IPv4 地址。").arg(ip));
        return;
    }
    const auto port = static_cast<quint16>(ui->spinBoxPort->value());

    if (m_sock->state() == QAbstractSocket::ConnectedState
        || m_sock->state() == QAbstractSocket::ConnectingState) {
        logLine(tr("已连接或正在连接中。"));
        return;
    }

    logLine(tr("正在连接到 %1:%2 ...").arg(addr.toString()).arg(port));
    m_sock->connectToHost(addr, port);
}

void etherconfigwidget::disconnectFromServer()
{
    if (m_sock->state() == QAbstractSocket::ConnectedState) {
        logLine(tr("正在断开连接..."));
        m_sock->disconnectFromHost();
    } else {
        m_sock->abort();
        logLine(tr("未处于连接状态，已中止套接字。"));
        syncButtons();
    }
}

void etherconfigwidget::on_btnConnect_clicked()
{
    if (m_sock->state() == QAbstractSocket::ConnectedState)
        disconnectFromServer();
    else
        connectToServer();
}

void etherconfigwidget::on_btnSendAll_clicked()
{
    startSequence();
}

void etherconfigwidget::on_btnClearLog_clicked()
{
    ui->textEditLog->clear();
}

void etherconfigwidget::onSocketConnected()
{
    logLine(tr("TCP 已连接。"));
    syncButtons();
}

void etherconfigwidget::onSocketDisconnected()
{
    m_stepTimer.stop();
    m_ackTimer.stop();
    m_rxBuffer.clear();
    m_lastSent.clear();
    m_sequenceActive = false;
    logLine(tr("TCP 已断开。"));
    syncButtons();
}

void etherconfigwidget::onSocketErrorOccurred(QAbstractSocket::SocketError)
{
    m_ackTimer.stop();
    m_stepTimer.stop();
    m_lastSent.clear();
    m_sequenceActive = false;
    logLineError(tr("套接字错误：%1").arg(m_sock->errorString()));
    syncButtons();
}

void etherconfigwidget::onAckTimeout()
{
    if (!m_sequenceActive)
        return;
    abortSequence(tr("等待第 %1 步回显超时（%2 ms），未收到网关应答，配置序列已中止。")
                      .arg(m_sequenceIndex + 1)
                      .arg(m_ackTimeoutMs));
}

void etherconfigwidget::onSocketReadyRead()
{
    m_rxBuffer += m_sock->readAll();

    while (m_rxBuffer.size() >= kFrameLen) {
        const QByteArray frame = m_rxBuffer.left(kFrameLen);
        m_rxBuffer.remove(0, kFrameLen);

        logLine(tr("接收 RX：%1").arg(toHexSpaced(frame)));

        // 第 1、2 步需要 13 字节原样回显 ACK；第 3 步（重启）不等回显，按 kRebootWaitMs 结束。
        // 仅在确实等待回显时处理 ACK，避免两步之间 200 ms 延迟内的重复帧推进到下一步。
        if (m_sequenceActive && m_ackTimer.isActive()
            && (m_sequenceIndex == 0 || m_sequenceIndex == 1)) {
            if (!m_lastSent.isEmpty() && frame == m_lastSent) {
                m_ackTimer.stop();
                logLine(tr("应答 ACK：回显与上次发送一致。"));
                ++m_sequenceIndex;
                logLine(tr("等待 %1 ms 后发送第 %2 步...").arg(kStepDelayMs).arg(m_sequenceIndex + 1));
                m_stepTimer.start(kStepDelayMs);
            } else {
                logLine(tr("应答 ACK：回显与上次发送不一致（忽略该帧）。"));
            }
        } else {
            logLine(tr("收到数据（当前步骤不需要 ACK）。"));
        }
    }
}

QHostAddress etherconfigwidget::selectedBmsIp() const
{
    return QHostAddress(ui->cmbBMSip->currentText().trimmed());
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
    cmd.append(char((v >> 8) & 0xFF));
    cmd.append(char((v >> 0) & 0xFF));
    return cmd;
}

QByteArray etherconfigwidget::cmdSaveToEeprom() const
{
    return QByteArray::fromHex("10000008010301000000000000");
}

QByteArray etherconfigwidget::cmdReboot() const
{
    return QByteArray::fromHex("10000008010302000000000000");
}

void etherconfigwidget::startSequence()
{
    if (m_sock->state() != QAbstractSocket::ConnectedState) {
        logLine(tr("请先连接网关。"));
        return;
    }
    if (m_sequenceActive)
        return;
    m_stepTimer.stop();
    m_ackTimer.stop();
    m_rxBuffer.clear();
    m_sequenceIndex = 0;
    m_sequenceActive = true;
    syncButtons();
    logLine(tr("开始发送配置序列（第 1、2 步按回显 ACK 推进，单步超时 %1 ms）。").arg(m_ackTimeoutMs));
    sendNextInSequence();
}

void etherconfigwidget::sendNextInSequence()
{
    if (m_sock->state() != QAbstractSocket::ConnectedState) {
        abortSequence(tr("发送序列已停止：套接字未连接。"));
        return;
    }
    QByteArray cmd;
    QString desc;
    if (m_sequenceIndex == 0) {
        const QHostAddress ip = selectedBmsIp();
        cmd = cmdSetCan1TargetIp(ip);
        desc = tr("1）设置 CAN1 目标主机 IP = %1（等待回显 ACK）").arg(ip.toString());
    } else if (m_sequenceIndex == 1) {
        cmd = cmdSaveToEeprom();
        desc = tr("2）保存参数到 EEPROM（等待回显 ACK）");
    } else if (m_sequenceIndex == 2) {
        cmd = cmdReboot();
        desc = tr("3）重启网关（等待 %1 秒后生效）").arg(kRebootWaitMs / 1000);
    } else {
        m_sequenceActive = false;
        m_lastSent.clear();
        logLine(tr("发送序列完成。"));
        syncButtons();
        return;
    }

    m_lastSent = cmd;
    const qint64 n = m_sock->write(cmd);
    m_sock->flush();
    if (n != cmd.size()) {
        abortSequence(tr("发送第 %1 步失败：%2").arg(m_sequenceIndex + 1).arg(m_sock->errorString()));
        return;
    }

    logLine(tr("发送 TX：%1 字节：%2").arg(n).arg(toHexSpaced(cmd)));
    logLineBlue(desc);
    if (m_sequenceIndex == 2) {
        logLine(tr("等待 %1 秒以完成重启...").arg(kRebootWaitMs / 1000));
        m_sequenceIndex = 3;
        m_stepTimer.start(kRebootWaitMs);
        return;
    }
    m_ackTimer.start(m_ackTimeoutMs);
}
