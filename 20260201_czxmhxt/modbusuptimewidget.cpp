// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"

#include <QCoreApplication>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>

namespace {
constexpr int ConnectTimeoutMs = 3000;
constexpr int ReadTimeoutMs = 1500;
constexpr int PollIntervalMs = 1000;
constexpr int ResponseSize = 21;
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
    , m_appVersion(new QLabel(tr("未读取"), this))
    , m_bootVersion(new QLabel(tr("未读取"), this))
    , m_connectButton(new QPushButton(tr("连接"), this))
    , m_disconnectButton(new QPushButton(tr("断开"), this))
{
    auto *form = new QFormLayout(this);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_connectButton);
    buttons->addWidget(m_disconnectButton);
    buttons->addStretch();
    m_connectButton->setObjectName(QStringLiteral("modbusUptimeConnect"));
    m_disconnectButton->setObjectName(QStringLiteral("modbusUptimeDisconnect"));
    m_value->setObjectName(QStringLiteral("modbusUptimeValue"));
    m_state->setObjectName(QStringLiteral("modbusUptimeState"));
    m_bootVersion->setObjectName(QStringLiteral("modbusBootVersion"));
    m_value->setText(QStringLiteral("—"));
    m_disconnectButton->setEnabled(false);
    form->addRow(tr("固定地址"), new QLabel(QStringLiteral("%1:%2").arg(m_address.toString()).arg(m_port), this));
    form->addRow(tr("通信状态"), m_state);
    form->addRow(tr("运行时间（秒）"), m_value);
    form->addRow(tr("应用固件"), m_appVersion);
    form->addRow(tr("Bootloader"), m_bootVersion);
    form->addRow(tr("本地上位机"), new QLabel(QCoreApplication::applicationVersion(), this));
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

    // MBAP + FC03, PDU address 0x0042, quantity 2.
    startRead(QByteArray::fromHex("000000000006010300420002"));
}

void ModbusUptimeWidget::startRead(QByteArray request)
{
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

    m_response += m_socket.read(ResponseSize + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const quint16 length = word(m_response, 4);
    const quint16 normalLength = m_pendingVersion ? 15 : 7;
    if (word(m_response, 0) != m_transaction || word(m_response, 2) != 0 ||
        octet(m_response, 6) != UnitId || (length != normalLength && length != 3) ||
        m_response.size() > 6 + length) {
        stopConnection(tr("Modbus 响应不匹配，数据失效"));
        return;
    }
    if (m_response.size() < 6 + length)
        return;

    if (m_pendingVersion) {
        m_pendingVersion = false;
        m_pending = false;
        m_deadline.stop();
        if (length == 3 && octet(m_response, 7) == 0x83 && octet(m_response, 8) == 2) {
            m_appVersion->setText(tr("固件未提供版本"));
            m_bootVersion->setText(tr("未报告"));
            return;
        }
        if (length != normalLength || octet(m_response, 7) != 3 || octet(m_response, 8) != 12) {
            stopConnection(tr("版本响应格式错误，数据失效"));
            return;
        }
        if (word(m_response, 9) != 1) {
            m_appVersion->setText(tr("版本格式不支持"));
            m_bootVersion->setText(tr("未报告"));
            return;
        }
        m_appVersion->setText(QString::number(word(m_response, 11)));
        if (word(m_response, 13) & 1)
            m_bootVersion->setText(QStringLiteral("%1.%2.%3").arg(word(m_response, 15))
                                   .arg(word(m_response, 17)).arg(word(m_response, 19)));
        else
            m_bootVersion->setText(tr("未报告"));
        return;
    }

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
    if (!m_versionRead) {
        m_versionRead = true;
        m_pendingVersion = true;
        startRead(QByteArray::fromHex("000000000006010300040006"));
    }
}

void ModbusUptimeWidget::stopConnection(const QString &status)
{
    m_active = false;
    m_pending = false;
    m_versionRead = false;
    m_pendingVersion = false;
    m_appVersion->setText(tr("未读取"));
    m_bootVersion->setText(tr("未读取"));
    m_pollTimer.stop();
    m_deadline.stop();
    m_response.clear();
    m_socket.abort();
    m_value->setText(QStringLiteral("—"));
    m_state->setText(status);
    m_connectButton->setEnabled(true);
    m_disconnectButton->setEnabled(false);
}
