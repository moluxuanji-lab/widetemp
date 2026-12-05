// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"
#include "devicerestartbutton.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>

namespace {
constexpr int ConnectTimeoutMs = 3000;
constexpr int ReadTimeoutMs = 1500;
constexpr int PollIntervalMs = 1000;
constexpr int ResponseSize = 13;
constexpr quint8 UnitId = 1;

quint8 octet(const QByteArray &bytes, int index)
{
    return static_cast<quint8>(bytes.at(index));
}

quint16 word(const QByteArray &bytes, int index)
{
    return (quint16(octet(bytes, index)) << 8) | octet(bytes, index + 1);
}
}

ModbusUptimeWidget::ModbusUptimeWidget(QWidget *parent, QHostAddress address, quint16 port)
    : QWidget(parent)
    , m_address(address)
    , m_port(port)
    , m_value(new QLabel(this))
    , m_state(new QLabel(tr("未连接"), this))
    , m_connectButton(new QPushButton(tr("连接"), this))
    , m_disconnectButton(new QPushButton(tr("断开"), this))
{
    auto *form = new QFormLayout(this);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_connectButton);
    buttons->addWidget(m_disconnectButton);
    auto *restartButton = new DeviceRestartButton(this);
    buttons->addWidget(restartButton);
#ifdef WIDETEMP_RESTART_BENCH
    m_restartButton = restartButton;
    connect(m_restartButton, &DeviceRestartButton::restartRequested, this, [this](quint64 id) {
        if (!m_active || !m_armed || m_socket.state() != QAbstractSocket::ConnectedState) {
            m_restartButton->finishRestartRequest(id);
            return;
        }
        m_restartRequestId = id;
        if (!m_pending)
            sendRestartOperation(PendingOperation::Restart);
    });
#endif
    buttons->addStretch();
    m_connectButton->setObjectName(QStringLiteral("modbusUptimeConnect"));
    m_disconnectButton->setObjectName(QStringLiteral("modbusUptimeDisconnect"));
    m_value->setObjectName(QStringLiteral("modbusUptimeValue"));
    m_state->setObjectName(QStringLiteral("modbusUptimeState"));
    m_value->setText(QStringLiteral("—"));
    m_disconnectButton->setEnabled(false);
    form->addRow(tr("固定地址"), new QLabel(QStringLiteral("%1:%2").arg(m_address.toString()).arg(m_port), this));
    form->addRow(tr("通信状态"), m_state);
    form->addRow(tr("运行时间（秒）"), m_value);
    form->addRow(buttons);

    m_socket.setReadBufferSize(ResponseSize + 1);
    m_pollTimer.setInterval(PollIntervalMs);
    m_deadline.setSingleShot(true);

    connect(m_connectButton, &QPushButton::clicked, this, &ModbusUptimeWidget::startConnection);
    connect(m_disconnectButton, &QPushButton::clicked, this, [this] { stopConnection(tr("已断开")); });
    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        m_deadline.stop();
        m_state->setText(tr("已连接，等待读取"));
        m_pollTimer.start();
        sendRead();
    });
    connect(&m_socket, &QTcpSocket::disconnected, this, [this] {
        if (m_active)
            stopConnection(tr("连接已中断，数据失效"));
    });
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    connect(&m_socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
#else
    connect(&m_socket, QOverload<QAbstractSocket::SocketError>::of(&QTcpSocket::error), this, [this](QAbstractSocket::SocketError) {
#endif
        if (m_active)
            stopConnection(m_pending || m_pollTimer.isActive() ? tr("连接已中断，数据失效")
                                                                : tr("连接失败"));
    });
    connect(&m_socket, &QTcpSocket::readyRead, this, &ModbusUptimeWidget::receiveRead);
    connect(&m_pollTimer, &QTimer::timeout, this, &ModbusUptimeWidget::sendRead);
    connect(&m_deadline, &QTimer::timeout, this, [this] {
#ifdef WIDETEMP_RESTART_BENCH
        if (m_pending && m_operation == PendingOperation::Restart) {
            stopConnection(tr("未收到重启应答，请重新连接确认设备状态"));
            return;
        }
#endif
        stopConnection(m_pending ? tr("读取超时，数据失效") : tr("连接超时"));
    });
}

ModbusUptimeWidget::~ModbusUptimeWidget()
{
    disconnect(&m_socket, nullptr, this, nullptr);
    m_socket.abort();
}

void ModbusUptimeWidget::startConnection()
{
    if (m_active)
        return;
    m_active = true;
#ifdef WIDETEMP_RESTART_BENCH
    m_probeSupported = true;
#endif
    m_connectButton->setEnabled(false);
    m_disconnectButton->setEnabled(true);
    m_state->setText(tr("连接中"));
    m_value->setText(QStringLiteral("—"));
    m_deadline.start(ConnectTimeoutMs);
    m_socket.connectToHost(m_address, m_port);
}

void ModbusUptimeWidget::sendRead()
{
    if (!m_active || m_pending || m_socket.state() != QAbstractSocket::ConnectedState)
        return;

#ifdef WIDETEMP_RESTART_BENCH
    m_operation = PendingOperation::Uptime;
#endif
    // MBAP + FC03, PDU address 0x0042, quantity 2.
    QByteArray request = QByteArray::fromHex("000000000006010300420002");
    ++m_transaction;
    request[0] = static_cast<char>(m_transaction >> 8);
    request[1] = static_cast<char>(m_transaction);
    m_response.clear();
    m_pending = true;
    m_deadline.start(ReadTimeoutMs);
    if (m_socket.write(request) != request.size())
        stopConnection(tr("请求发送失败，数据失效"));
}

void ModbusUptimeWidget::receiveRead()
{
    if (!m_active)
        return;
    if (!m_pending) {
        stopConnection(tr("收到非预期响应，数据失效"));
        return;
    }

#ifdef WIDETEMP_RESTART_BENCH
    if (m_operation != PendingOperation::Uptime) {
        receiveRestartOperation();
        return;
    }
#endif
    m_response += m_socket.read(ResponseSize + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const quint16 length = word(m_response, 4);
    if (word(m_response, 0) != m_transaction || word(m_response, 2) != 0 ||
        octet(m_response, 6) != UnitId || (length != 7 && length != 3) ||
        m_response.size() > 6 + length) {
        stopConnection(tr("Modbus 响应不匹配，数据失效"));
        return;
    }
    if (m_response.size() < 6 + length)
        return;

    if (length == 3 && octet(m_response, 7) == 0x83) {
        stopConnection(tr("Modbus 异常（0x%1），数据失效").arg(octet(m_response, 8), 2, 16, QLatin1Char('0')));
        return;
    }
    if (length != 7 || octet(m_response, 7) != 3 || octet(m_response, 8) != 4) {
        stopConnection(tr("Modbus 数据格式错误，数据失效"));
        return;
    }

    const quint32 seconds = (quint32(word(m_response, 9)) << 16) | word(m_response, 11);
    m_pending = false;
    m_deadline.stop();
    m_value->setText(QString::number(seconds));
    m_state->setText(tr("在线，数据有效"));
#ifdef WIDETEMP_RESTART_BENCH
    if (m_restartRequestId && m_armed)
        sendRestartOperation(PendingOperation::Restart);
    else if (m_probeSupported)
        sendRestartOperation(PendingOperation::Capability);
#endif
}

void ModbusUptimeWidget::stopConnection(const QString &status)
{
    m_active = false;
#ifdef WIDETEMP_RESTART_BENCH
    finishRestart();
    m_operation = PendingOperation::Uptime;
#endif
    m_pending = false;
    m_pollTimer.stop();
    m_deadline.stop();
    m_response.clear();
    m_socket.abort();
    m_value->setText(QStringLiteral("—"));
    m_state->setText(status);
    m_connectButton->setEnabled(true);
    m_disconnectButton->setEnabled(false);
}


#ifdef WIDETEMP_RESTART_BENCH
void ModbusUptimeWidget::sendRestartOperation(PendingOperation operation)
{
    if (!m_active || m_pending || m_socket.state() != QAbstractSocket::ConnectedState)
        return;
    QByteArray request = QByteArray::fromHex(operation == PendingOperation::Restart
        ? "000000000006010603100001" : "000000000006010303100001");
    ++m_transaction;
    request[0] = static_cast<char>(m_transaction >> 8);
    request[1] = static_cast<char>(m_transaction);
    m_operation = operation;
    m_response.clear();
    m_pending = true;
    if (operation == PendingOperation::Restart) {
        m_armed = false;
        m_restartButton->setRestartAvailable(false);
    }
    m_deadline.start(ReadTimeoutMs);
    if (m_socket.write(request) != request.size())
        stopConnection(tr("请求发送失败，数据失效"));
}

void ModbusUptimeWidget::receiveRestartOperation()
{
    m_response += m_socket.read(ResponseSize + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const quint16 length = word(m_response, 4);
    const bool restart = m_operation == PendingOperation::Restart;
    const quint8 function = restart ? 6 : 3;
    if (word(m_response, 0) != m_transaction || word(m_response, 2) != 0 ||
        octet(m_response, 6) != UnitId || (length != 3 && length != (restart ? 6 : 5)) ||
        m_response.size() > 6 + length) {
        stopConnection(tr("Modbus 响应不匹配，数据失效"));
        return;
    }
    if (m_response.size() < 6 + length)
        return;

    if (length == 3 && octet(m_response, 7) == (function | 0x80)) {
        m_pending = false;
        m_deadline.stop();
        finishRestart();
        if (restart)
            m_state->setText(tr("设备拒绝重启请求"));
        else
            m_probeSupported = false;
        return;
    }
    if (restart && length == 6 && octet(m_response, 7) == 6 &&
        word(m_response, 8) == 0x0310 && word(m_response, 10) == 1) {
        stopConnection(tr("设备已接受重启请求，请重新连接确认"));
        return;
    }
    if (!restart && length == 5 && octet(m_response, 7) == 3 &&
        octet(m_response, 8) == 2 && word(m_response, 9) <= 1) {
        m_pending = false;
        m_deadline.stop();
        m_armed = word(m_response, 9) == 1;
        if (!m_armed)
            finishRestart();
        else {
            m_restartButton->setRestartAvailable(true);
            if (m_restartRequestId)
                sendRestartOperation(PendingOperation::Restart);
        }
        return;
    }
    stopConnection(tr("Modbus 数据格式错误，数据失效"));
}

void ModbusUptimeWidget::finishRestart()
{
    m_armed = false;
    m_restartButton->setRestartAvailable(false);
    if (m_restartRequestId)
        m_restartButton->finishRestartRequest(m_restartRequestId);
    m_restartRequestId = 0;
}
#endif
