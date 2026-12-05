// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStringList>

#include <initializer_list>

namespace {
constexpr int ConnectTimeoutMs = 3000;
constexpr int ReadTimeoutMs = 1500;
constexpr int PollIntervalMs = 1000;
constexpr int MaxResponseSize = 21;
constexpr quint16 SnapshotValid = 0x8000u;
constexpr quint8 UnitId = 1;

quint8 octet(const QByteArray &bytes, int index)
{
    return static_cast<quint8>(bytes.at(index));
}

quint16 word(const QByteArray &bytes, int index)
{
    return (quint16(octet(bytes, index)) << 8) | octet(bytes, index + 1);
}

QString summary(quint16 flags, std::initializer_list<QString> labels, const QString &empty)
{
    QStringList items;
    quint16 mask = 1;
    for (const auto &label : labels) {
        if (flags & mask)
            items << label;
        mask <<= 1;
    }
    return items.isEmpty() ? empty : items.join(QStringLiteral("、"));
}
}

ModbusUptimeWidget::ModbusUptimeWidget(QWidget *parent, QHostAddress address, quint16 port)
    : QWidget(parent)
    , m_address(address)
    , m_port(port)
    , m_value(new QLabel(this))
    , m_state(new QLabel(tr("未连接"), this))
    , m_boardStatus(new QLabel(this))
    , m_boardFaults(new QLabel(this))
    , m_bootCause(new QLabel(this))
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
    m_boardStatus->setObjectName(QStringLiteral("modbusBoardStatus"));
    m_boardFaults->setObjectName(QStringLiteral("modbusBoardFaults"));
    m_bootCause->setObjectName(QStringLiteral("modbusBootCause"));
    for (auto *label : {m_boardStatus, m_boardFaults, m_bootCause})
        label->setWordWrap(true);
    clearDiagnostics();
    m_value->setText(QStringLiteral("—"));
    m_disconnectButton->setEnabled(false);
    form->addRow(tr("固定地址"), new QLabel(QStringLiteral("%1:%2").arg(m_address.toString()).arg(m_port), this));
    form->addRow(tr("通信状态"), m_state);
    form->addRow(tr("运行时间（秒）"), m_value);
    form->addRow(tr("板卡状态（CCU 快照）"), m_boardStatus);
    form->addRow(tr("板卡故障（CCU 快照）"), m_boardFaults);
    form->addRow(tr("启动原因"), m_bootCause);
    form->addRow(buttons);

    m_socket.setReadBufferSize(MaxResponseSize + 1);
    m_pollTimer.setInterval(PollIntervalMs);
    m_deadline.setSingleShot(true);

    connect(m_connectButton, &QPushButton::clicked, this, &ModbusUptimeWidget::startConnection);
    connect(m_disconnectButton, &QPushButton::clicked, this, [this] { stopConnection(tr("已断开")); });
    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        m_deadline.stop();
        m_uptimeOnly = false;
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

    // FC03: full diagnostic snapshot, or the pre-existing uptime pair.
    QByteArray request = QByteArray::fromHex(m_uptimeOnly ? "000000000006010300420002"
                                                        : "000000000006010300400006");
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

    m_response += m_socket.read(MaxResponseSize + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const quint16 length = word(m_response, 4);
    const quint16 dataBytes = m_uptimeOnly ? 4 : 12;
    if (word(m_response, 0) != m_transaction || word(m_response, 2) != 0 ||
        octet(m_response, 6) != UnitId || (length != 3 + dataBytes && length != 3) ||
        m_response.size() > 6 + length) {
        stopConnection(tr("Modbus 响应不匹配，数据失效"));
        return;
    }
    if (m_response.size() < 6 + length)
        return;

    if (length == 3 && octet(m_response, 7) == 0x83) {
        const quint8 exception = octet(m_response, 8);
        if (!m_uptimeOnly && exception == 2) {
            m_uptimeOnly = true;
            m_pending = false;
            m_deadline.stop();
            clearDiagnostics();
            sendRead();
            return;
        }
        stopConnection(tr("Modbus 异常（0x%1），数据失效").arg(exception, 2, 16, QLatin1Char('0')));
        return;
    }
    if (length != 3 + dataBytes || octet(m_response, 7) != 3 || octet(m_response, 8) != dataBytes) {
        stopConnection(tr("Modbus 数据格式错误，数据失效"));
        return;
    }

    const int uptimeOffset = m_uptimeOnly ? 9 : 13;
    const quint32 seconds = (quint32(word(m_response, uptimeOffset)) << 16)
                          | word(m_response, uptimeOffset + 2);
    if (m_uptimeOnly) {
        for (auto *label : {m_boardStatus, m_boardFaults, m_bootCause})
            label->setText(tr("旧版固件不支持"));
    } else {
        const quint16 status = word(m_response, 9);
        const quint16 faults = word(m_response, 11);
        m_boardStatus->setText(status & SnapshotValid
            ? summary(status, {tr("一级报警"), tr("二级报警"), tr("阀门开启")}, tr("未报告报警或开阀"))
            : tr("未知（尚无快照）"));
        m_boardFaults->setText(faults & SnapshotValid
            ? summary(faults, {tr("总线开路"), tr("BMS 通信超时"), tr("压力故障"), tr("动作故障"),
                              tr("反馈故障"), tr("CCU 离线"), tr("CCU 发送故障"), tr("CCU 接收故障"),
                              tr("CCU 校验故障")}, tr("快照未报告故障"))
            : tr("未知（尚无快照）"));
        const quint16 code = word(m_response, 17);
        const quint16 raw = word(m_response, 19);
        QString cause;
        switch (code) {
        case 1: cause = tr("欠压复位"); break;
        case 2: cause = tr("复位引脚"); break;
        case 3: cause = tr("上电复位"); break;
        case 4: cause = tr("软件复位"); break;
        case 5: cause = tr("独立看门狗"); break;
        case 6: cause = tr("窗口看门狗"); break;
        case 7: cause = tr("低功耗复位"); break;
        case 8: cause = tr("按钮重启"); break;
        case 9: cause = tr("上位机触发重启"); break;
        case 10: cause = tr("CCU 命令触发重启"); break;
        default: cause = code ? tr("未知（原因码 %1）").arg(code) : tr("未知"); break;
        }
        m_bootCause->setText(raw ? tr("%1；原始复位标志 0x%2")
                                      .arg(cause).arg(raw, 2, 16, QLatin1Char('0')) : cause);
    }
    m_pending = false;
    m_deadline.stop();
    m_value->setText(QString::number(seconds));
    m_state->setText(tr("在线，数据有效"));
}

void ModbusUptimeWidget::clearDiagnostics()
{
    for (auto *label : {m_boardStatus, m_boardFaults, m_bootCause})
        label->setText(QStringLiteral("—"));
}

void ModbusUptimeWidget::stopConnection(const QString &status)
{
    m_active = false;
    m_pending = false;
    m_pollTimer.stop();
    m_deadline.stop();
    m_response.clear();
    m_socket.abort();
    clearDiagnostics();
    m_value->setText(QStringLiteral("—"));
    m_state->setText(status);
    m_connectButton->setEnabled(true);
    m_disconnectButton->setEnabled(false);
}
