// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"
#include "detectorpanel.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace {
constexpr int ConnectTimeoutMs = 3000;
constexpr int ReadTimeoutMs = 1500;
constexpr int PollIntervalMs = 1000;
constexpr quint16 UptimeAddress = 0x0042;
constexpr quint16 UptimeRegisters = 2;
constexpr int MaxResponseSize = 9 + DetectorTelemetry::PayloadBytes;
constexpr quint8 UnitId = 1;

quint8 octet(const QByteArray &bytes, int index)
{
    return static_cast<quint8>(bytes.at(index));
}

quint16 word(const QByteArray &bytes, int index)
{
    return (quint16(octet(bytes, index)) << 8) | octet(bytes, index + 1);
}

void setWord(QByteArray &bytes, int index, quint16 value)
{
    bytes[index] = static_cast<char>(value >> 8);
    bytes[index + 1] = static_cast<char>(value);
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
    , m_detectorPanel(new DetectorPanel(this))
{
    qRegisterMetaType<DetectorTelemetry::Snapshot>();
    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_connectButton);
    buttons->addWidget(m_disconnectButton);
    buttons->addStretch();
    m_connectButton->setObjectName(QStringLiteral("modbusUptimeConnect"));
    m_disconnectButton->setObjectName(QStringLiteral("modbusUptimeDisconnect"));
    m_value->setObjectName(QStringLiteral("modbusUptimeValue"));
    m_state->setObjectName(QStringLiteral("modbusUptimeState"));
    m_value->setText(QStringLiteral("—"));
    m_disconnectButton->setEnabled(false);
    form->addRow(tr("固定地址"), new QLabel(QStringLiteral("%1:%2").arg(m_address.toString()).arg(m_port), this));
    form->addRow(tr("上位机通信（运行时间）"), m_state);
    form->addRow(tr("运行时间（秒）"), m_value);
    form->addRow(buttons);
    layout->addLayout(form);
    layout->addWidget(m_detectorPanel, 1);

    m_socket.setReadBufferSize(MaxResponseSize + 1);
    m_pollTimer.setInterval(PollIntervalMs);
    m_deadline.setSingleShot(true);

    connect(m_connectButton, &QPushButton::clicked, this, &ModbusUptimeWidget::startConnection);
    connect(m_disconnectButton, &QPushButton::clicked, this, [this] { stopConnection(tr("已断开")); });
    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        m_deadline.stop();
        m_state->setText(tr("已连接，等待读取"));
        m_detectorPanel->setUnavailable(tr("等待快照"));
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
            stopConnection(m_pending != ReadKind::None || m_pollTimer.isActive() ? tr("连接已中断，数据失效")
                                                                : tr("连接失败"));
    });
    connect(&m_socket, &QTcpSocket::readyRead, this, &ModbusUptimeWidget::receiveRead);
    connect(&m_pollTimer, &QTimer::timeout, this, &ModbusUptimeWidget::sendRead);
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        stopConnection(m_pending != ReadKind::None ? tr("读取超时，数据失效") : tr("连接超时"));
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
    m_telemetryUnsupported = false;
    m_detectorPanel->setUnavailable(tr("连接中"));
    m_connectButton->setEnabled(false);
    m_disconnectButton->setEnabled(true);
    m_state->setText(tr("连接中"));
    m_value->setText(QStringLiteral("—"));
    m_deadline.start(ConnectTimeoutMs);
    m_socket.connectToHost(m_address, m_port);
}

void ModbusUptimeWidget::sendRead()
{
    sendRequest(ReadKind::Uptime);
}

void ModbusUptimeWidget::sendRequest(ReadKind kind)
{
    if (!m_active || m_pending != ReadKind::None || m_socket.state() != QAbstractSocket::ConnectedState)
        return;

    // Both requests use the one existing controller session and FC03 only.
    QByteArray request = QByteArray::fromHex("000000000006010300000000");
    setWord(request, 0, ++m_transaction);
    setWord(request, 8, kind == ReadKind::Uptime ? UptimeAddress : DetectorTelemetry::Address);
    setWord(request, 10, kind == ReadKind::Uptime ? UptimeRegisters : DetectorTelemetry::RegisterCount);
    m_response.clear();
    m_pending = kind;
    m_deadline.start(ReadTimeoutMs);
    if (m_socket.write(request) != request.size())
        stopConnection(tr("请求发送失败，数据失效"));
}

void ModbusUptimeWidget::receiveRead()
{
    if (!m_active)
        return;
    if (m_pending == ReadKind::None) {
        stopConnection(tr("收到非预期响应，数据失效"));
        return;
    }

    const ReadKind kind = m_pending;
    const quint16 bytes = kind == ReadKind::Uptime ? 2 * UptimeRegisters : DetectorTelemetry::PayloadBytes;
    const int normalLength = 3 + bytes;
    m_response += m_socket.read(6 + normalLength + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const quint16 length = word(m_response, 4);
    if (word(m_response, 0) != m_transaction || word(m_response, 2) != 0 ||
        octet(m_response, 6) != UnitId || (length != normalLength && length != 3) ||
        m_response.size() > 6 + length) {
        stopConnection(tr("Modbus 响应不匹配，数据失效"));
        return;
    }
    if (m_response.size() < 6 + length)
        return;

    if (length == 3 && octet(m_response, 7) == 0x83) {
        const auto code = octet(m_response, 8);
        const auto reason = tr("Modbus 异常（0x%1），数据失效").arg(code, 2, 16, QLatin1Char('0'));
        if (kind == ReadKind::Uptime) {
            stopConnection(reason);
        } else {
            m_pending = ReadKind::None;
            m_deadline.stop();
            // Legacy uptime-only firmware returns Illegal Data Address here.
            m_telemetryUnsupported = code == 0x02;
            invalidateDetectors(m_telemetryUnsupported ? tr("当前固件未提供探测器数据") : reason);
        }
        return;
    }
    if (length != normalLength || octet(m_response, 7) != 3 || octet(m_response, 8) != bytes) {
        stopConnection(tr("Modbus 数据格式错误，数据失效"));
        return;
    }

    m_pending = ReadKind::None;
    m_deadline.stop();
    if (kind == ReadKind::Uptime) {
        const quint32 seconds = (quint32(word(m_response, 9)) << 16) | word(m_response, 11);
        m_value->setText(QString::number(seconds));
        m_state->setText(tr("在线，数据有效"));
        if (!m_telemetryUnsupported)
            sendRequest(ReadKind::Detectors);
        return;
    }

    const auto snapshot = DetectorTelemetry::decode(m_response.mid(9), QDateTime::currentDateTimeUtc());
    if (!snapshot) {
        invalidateDetectors(tr("探测器数据格式不匹配"));
        return;
    }
    m_detectorPanel->present(*snapshot);
    m_detectorStreamActive = true;
    emit detectorSnapshotReceived(*snapshot);
}

void ModbusUptimeWidget::invalidateDetectors(const QString &reason)
{
    const bool hadStream = m_detectorStreamActive;
    m_detectorStreamActive = false;
    const QDateTime atUtc = hadStream ? QDateTime::currentDateTimeUtc() : QDateTime{};
    m_detectorPanel->setUnavailable(reason, atUtc);
    if (hadStream)
        emit detectorStreamInterrupted(atUtc);
}

void ModbusUptimeWidget::stopConnection(const QString &status)
{
    m_active = false;
    m_pending = ReadKind::None;
    m_pollTimer.stop();
    m_deadline.stop();
    m_response.clear();
    m_socket.abort();
    m_value->setText(QStringLiteral("—"));
    m_state->setText(status);
    m_connectButton->setEnabled(true);
    m_disconnectButton->setEnabled(false);
    invalidateDetectors(status);
}
