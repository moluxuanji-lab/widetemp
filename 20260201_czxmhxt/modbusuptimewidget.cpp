// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"

#include <array>

#include <QCoreApplication>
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
constexpr std::array RetryDelayMs = {1000, 2000, 4000, 8000, 10000};
constexpr int UptimeDataBytes = 4;
constexpr int DiagnosticsDataBytes = 8;
constexpr int BoardDataBytes = 12;
constexpr int MaxResponseSize = 9 + BoardDataBytes;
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

quint32 dword(const QByteArray &bytes, int index)
{
    return (quint32(word(bytes, index)) << 16) | word(bytes, index + 2);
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
    , m_appVersion(new QLabel(tr("未读取"), this))
    , m_bootVersion(new QLabel(tr("未读取"), this))
    , m_boardStatus(new QLabel(this))
    , m_boardFaults(new QLabel(this))
    , m_bootCause(new QLabel(this))
    , m_connectButton(new QPushButton(tr("连接"), this))
    , m_disconnectButton(new QPushButton(tr("断开"), this))
    , m_requests(new QLabel(this))
    , m_exceptions(new QLabel(this))
    , m_diagnosticsState(new QLabel(this))
    , m_refreshDiagnosticsButton(new QPushButton(tr("读取 Modbus 诊断"), this))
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
    m_boardStatus->setObjectName(QStringLiteral("modbusBoardStatus"));
    m_boardFaults->setObjectName(QStringLiteral("modbusBoardFaults"));
    m_bootCause->setObjectName(QStringLiteral("modbusBootCause"));
    for (auto *label : {m_boardStatus, m_boardFaults, m_bootCause})
        label->setWordWrap(true);
    clearBoardStatus();
    m_value->setText(QStringLiteral("—"));
    m_state->setTextFormat(Qt::PlainText);
    m_disconnectButton->setEnabled(false);
    form->addRow(tr("通信状态"), m_state);
    form->addRow(tr("运行时间（秒）"), m_value);
    form->addRow(tr("板卡状态（CCU 快照）"), m_boardStatus);
    form->addRow(tr("板卡故障（CCU 快照）"), m_boardFaults);
    form->addRow(tr("启动原因"), m_bootCause);
    form->addRow(tr("应用固件"), m_appVersion);
    form->addRow(tr("Bootloader"), m_bootVersion);
    auto *desktopVersion = new QLabel(QCoreApplication::applicationVersion(), this);
    desktopVersion->setObjectName(QStringLiteral("modbusDesktopVersion"));
    form->addRow(tr("本地上位机"), desktopVersion);
    form->addRow(buttons);

    m_requests->setObjectName(QStringLiteral("modbusDiagnosticsRequests"));
    m_exceptions->setObjectName(QStringLiteral("modbusDiagnosticsExceptions"));
    m_diagnosticsState->setObjectName(QStringLiteral("modbusDiagnosticsState"));
    m_refreshDiagnosticsButton->setObjectName(QStringLiteral("modbusDiagnosticsRefresh"));
    resetDiagnostics(tr("未连接"));
    m_refreshDiagnosticsButton->setEnabled(false);
    form->addRow(tr("诊断状态"), m_diagnosticsState);
    form->addRow(tr("已接收请求"), m_requests);
    form->addRow(tr("异常响应"), m_exceptions);
    form->addRow(m_refreshDiagnosticsButton);

    m_socket.setReadBufferSize(MaxResponseSize + 1);
    m_pollTimer.setInterval(PollIntervalMs);
    m_deadline.setSingleShot(true);
    m_retryTimer.setSingleShot(true);
    m_retryTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_retryTimer, &QTimer::timeout, this, [this] {
        if (m_connectionState == ConnectionState::RetryWait)
            connectSocket();
    });

    connect(m_connectButton, &QPushButton::clicked, this, &ModbusUptimeWidget::startConnection);
    connect(m_disconnectButton, &QPushButton::clicked, this, [this] { stopConnection(tr("已断开")); });
    connect(m_refreshDiagnosticsButton, &QPushButton::clicked, this, [this] { sendRead(Read::Diagnostics); });
    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        if (m_connectionState != ConnectionState::Connecting)
            return;
        m_connectionState = ConnectionState::Connected;
        m_hadConnection = true;
        m_uptimeOnly = false;
        m_deadline.stop();
        m_state->setText(tr("已连接，等待读取"));
        m_pollTimer.start();
        resetDiagnostics(tr("未读取"));
        sendRead(Read::Uptime);
    });
    connect(&m_socket, &QTcpSocket::disconnected, this, [this] {
        if (m_connectionState == ConnectionState::Connected)
            handleConnectionLoss(tr("连接已中断"));
    });
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    connect(&m_socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
#else
    connect(&m_socket, QOverload<QAbstractSocket::SocketError>::of(&QTcpSocket::error), this, [this](QAbstractSocket::SocketError) {
#endif
        if (m_connectionState == ConnectionState::Connecting)
            handleConnectionLoss(tr("连接失败：%1").arg(m_socket.errorString()));
        else if (m_connectionState == ConnectionState::Connected)
            handleConnectionLoss(tr("连接已中断：%1").arg(m_socket.errorString()));
    });
    connect(&m_socket, &QTcpSocket::readyRead, this, &ModbusUptimeWidget::receiveRead);
    connect(&m_pollTimer, &QTimer::timeout, this, [this] { sendRead(Read::Uptime); });
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        if (m_connectionState == ConnectionState::Connecting)
            handleConnectionLoss(tr("连接超时"));
        else if (m_connectionState == ConnectionState::Connected && m_pending != Read::None)
            handleConnectionLoss(m_pending == Read::Diagnostics ? tr("诊断读取超时") : tr("读取超时"));
    });
}

ModbusUptimeWidget::~ModbusUptimeWidget()
{
    disconnect(&m_socket, nullptr, this, nullptr);
    m_socket.abort();
}

void ModbusUptimeWidget::startConnection()
{
    if (m_connectionState != ConnectionState::Idle)
        return;
    m_hadConnection = false;
    m_retryIndex = 0;
    m_connectButton->setEnabled(false);
    m_disconnectButton->setEnabled(true);
    connectSocket();
}

void ModbusUptimeWidget::connectSocket()
{
    m_connectionState = ConnectionState::Connecting;
    m_state->setText(m_hadConnection ? tr("正在重连，数据失效") : tr("连接中"));
    m_value->setText(QStringLiteral("—"));
    resetDiagnostics(tr("连接中"));
    m_deadline.start(ConnectTimeoutMs);
    m_socket.connectToHost(m_address, m_port);
}

void ModbusUptimeWidget::handleConnectionLoss(const QString &reason)
{
    if (!m_hadConnection) {
        stopConnection(tr("%1，请检查网线和设备后手动重试").arg(reason));
        return;
    }

    const int delayMs = RetryDelayMs[m_retryIndex];
    if (m_retryIndex < static_cast<int>(RetryDelayMs.size()) - 1)
        ++m_retryIndex;
    m_connectionState = ConnectionState::RetryWait;
    resetSocket();
    m_value->setText(QStringLiteral("—"));
    m_state->setText(tr("%1，数据失效，%2 秒后重连").arg(reason).arg(delayMs / 1000));
    m_retryTimer.start(delayMs);
}

void ModbusUptimeWidget::sendRead(Read read)
{
    if (m_connectionState != ConnectionState::Connected || m_pending != Read::None || m_socket.state() != QAbstractSocket::ConnectedState)
        return;

    const bool diagnostics = read == Read::Diagnostics;
    // MBAP + FC03 only: either 0x0042 / 2 or a whole diagnostics snapshot at 0x0300 / 4.
    QByteArray request = QByteArray::fromHex(diagnostics ? "000000000006010303000004"
                                                        : read == Read::Versions ? "000000000006010300040006"
                                                        : m_uptimeOnly ? "000000000006010300420002"
                                                                       : "000000000006010300400006");
    if (diagnostics)
        resetDiagnostics(tr("正在读取"));
    ++m_transaction;
    request[0] = static_cast<char>(m_transaction >> 8);
    request[1] = static_cast<char>(m_transaction);
    m_response.clear();
    m_pending = read;
    m_refreshDiagnosticsButton->setEnabled(false);
    m_deadline.start(ReadTimeoutMs);
    if (m_socket.write(request) != request.size())
        handleConnectionLoss(tr("请求发送失败"));
}

void ModbusUptimeWidget::receiveRead()
{
    if (m_connectionState != ConnectionState::Connected)
        return;
    if (m_pending == Read::None) {
        stopConnection(tr("收到非预期响应，数据失效"));
        return;
    }

    m_response += m_socket.read(MaxResponseSize + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const bool diagnostics = m_pending == Read::Diagnostics;
    const bool versions = m_pending == Read::Versions;
    const int dataBytes = diagnostics ? DiagnosticsDataBytes : versions ? 12 : m_uptimeOnly ? UptimeDataBytes : BoardDataBytes;
    const int normalLength = 3 + dataBytes;
    const quint16 length = word(m_response, 4);
    if (word(m_response, 0) != m_transaction || word(m_response, 2) != 0 ||
        octet(m_response, 6) != UnitId || (length != normalLength && length != 3) ||
        m_response.size() > 6 + length) {
        stopConnection(tr("Modbus 响应不匹配，数据失效"));
        return;
    }
    if (m_response.size() < 6 + length)
        return;

    if (versions) {
        m_pending = Read::None;
        m_deadline.stop();
        m_refreshDiagnosticsButton->setEnabled(true);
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
        const quint8 code = octet(m_response, 8);
        if (diagnostics) {
            // A well-formed exception terminates only this read, not uptime polling.
            resetDiagnostics(code == 0x02 ? tr("设备不支持诊断计数器（0x02）")
                                         : tr("诊断读取失败（0x%1）").arg(code, 2, 16, QLatin1Char('0')));
            m_pending = Read::None;
            m_deadline.stop();
            m_refreshDiagnosticsButton->setEnabled(true);
        } else if (!m_uptimeOnly && code == 2) {
            m_uptimeOnly = true;
            m_pending = Read::None;
            m_deadline.stop();
            clearBoardStatus();
            sendRead(Read::Uptime);
        } else {
            stopConnection(tr("Modbus 异常（0x%1），数据失效").arg(code, 2, 16, QLatin1Char('0')));
        }
        return;
    }
    if (length != normalLength || octet(m_response, 7) != 3 || octet(m_response, 8) != dataBytes) {
        stopConnection(tr("Modbus 数据格式错误，数据失效"));
        return;
    }

    if (diagnostics) {
        m_requests->setText(QString::number(dword(m_response, 9)));
        m_exceptions->setText(QString::number(dword(m_response, 13)));
        m_diagnosticsState->setText(tr("诊断快照（手动读取，非实时）"));
    } else {
        m_retryIndex = 0;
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
        m_value->setText(QString::number(seconds));
        m_state->setText(tr("在线，数据有效"));
    }
    m_pending = Read::None;
    m_deadline.stop();
    if (!diagnostics && !m_versionRead) {
        m_versionRead = true;
        sendRead(Read::Versions);
        return;
    }
    m_refreshDiagnosticsButton->setEnabled(true);
}

void ModbusUptimeWidget::resetSocket()
{
    m_pending = Read::None;
    m_pollTimer.stop();
    m_deadline.stop();
    m_response.clear();
    m_refreshDiagnosticsButton->setEnabled(false);
    resetDiagnostics(tr("未连接"));
    clearBoardStatus();
    m_versionRead = false;
    m_appVersion->setText(tr("未读取"));
    m_bootVersion->setText(tr("未读取"));
    m_socket.abort();
}

void ModbusUptimeWidget::stopConnection(const QString &status)
{
    m_connectionState = ConnectionState::Idle;
    m_retryTimer.stop();
    resetSocket();
    m_value->setText(QStringLiteral("—"));
    m_state->setText(status);
    m_connectButton->setEnabled(true);
    m_disconnectButton->setEnabled(false);
}

void ModbusUptimeWidget::clearBoardStatus()
{
    for (auto *label : {m_boardStatus, m_boardFaults, m_bootCause})
        label->setText(QStringLiteral("—"));
}

void ModbusUptimeWidget::resetDiagnostics(const QString &status)
{
    m_requests->setText(QStringLiteral("—"));
    m_exceptions->setText(QStringLiteral("—"));
    m_diagnosticsState->setText(status);
}
