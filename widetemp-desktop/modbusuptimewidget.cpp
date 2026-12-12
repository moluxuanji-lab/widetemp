// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"
#include "devicerestartbutton.h"
#include "detectorpanel.h"
#include "modbusreadtags.h"
#include "fluentui.h"

#include <array>

#include <QCoreApplication>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QStringList>
#include <QVBoxLayout>
#include <initializer_list>

namespace {
constexpr int ConnectTimeoutMs = 3000;
constexpr int ReadTimeoutMs = 1500;
constexpr int PollIntervalMs = 1000;
constexpr std::array RetryDelayMs = {1000, 2000, 4000, 8000, 10000};
namespace Tags = ModbusReadTags;
constexpr Tags::Block DetectorBlock{DetectorTelemetry::Address, DetectorTelemetry::RegisterCount};
constexpr int MaxResponseSize = 9 + DetectorTelemetry::PayloadBytes;
constexpr quint16 SnapshotValid = 0x8000u;
constexpr quint8 UnitId = 1;

// View layout only. Keep the system palette and native controls, including
// their focus, disabled and high-contrast states.
QLabel *heading(const QString &text, int extraPoints, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    QFont font = label->font();
    if (font.pointSizeF() > 0)
        font.setPointSizeF(font.pointSizeF() + extraPoints);
    else if (font.pixelSize() > 0)
        font.setPixelSize(font.pixelSize() + extraPoints);
    font.setWeight(QFont::DemiBold);
    label->setFont(font);
    label->setWordWrap(true);
    return label;
}

QFormLayout *card(const QString &title, const QString &name, QWidget *parent)
{
    auto *frame = new QFrame(parent);
    frame->setObjectName(name);
    frame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    frame->setProperty("maintenanceCard", true);
    auto *stack = new QVBoxLayout(frame);
    stack->setContentsMargins(16, 13, 16, 15);
    stack->setSpacing(10);
    stack->addWidget(heading(title, 2, frame));
    auto *rows = new QFormLayout;
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setRowWrapPolicy(QFormLayout::WrapLongRows);
    rows->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    rows->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
    rows->setVerticalSpacing(7);
    rows->setHorizontalSpacing(14);
    stack->addLayout(rows);
    stack->addStretch();
    return rows;
}

class DetailCards final : public QWidget
{
public:
    explicit DetailCards(QWidget *parent) : QWidget(parent), grid(new QGridLayout(this))
    {
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(12);
    }

    void setCards(QWidget *versions, QWidget *diagnostics)
    {
        first = versions;
        second = diagnostics;
        arrange(width());
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        arrange(event->size().width());
    }

private:
    void arrange(int availableWidth)
    {
        const bool wide = availableWidth >= 660;
        if (!first || !second || (placed && wide == columns))
            return;
        placed = true;
        columns = wide;
        grid->removeWidget(first);
        grid->removeWidget(second);
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, wide ? 1 : 0);
        grid->addWidget(first, 0, 0, Qt::AlignTop);
        grid->addWidget(second, wide ? 0 : 1, wide ? 1 : 0, Qt::AlignTop);
    }

    QGridLayout *grid;
    QWidget *first = nullptr;
    QWidget *second = nullptr;
    bool placed = false;
    bool columns = false;
};

// Reflow the existing commands without changing their size, order, or connections.
class MaintenanceCommands final : public QWidget
{
public:
    explicit MaintenanceCommands(std::array<QPushButton *, 3> buttons, QWidget *parent)
        : QWidget(parent), buttons(buttons), grid(new QGridLayout(this))
    {
        setObjectName(QStringLiteral("maintenanceCommands"));
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(8);
        arrange(1);
    }

    QSize minimumSizeHint() const override
    {
        // The widest individual action, not the three-column arrangement, is
        // this container's minimum width. It can shrink and reflow.
        return QSize(commandWidth(), grid->minimumSize().height());
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        const int unit = commandWidth() + grid->horizontalSpacing();
        arrange(qBound(1, (event->size().width() + grid->horizontalSpacing()) / unit, 3));
    }

private:
    int commandWidth() const
    {
        int result = 1;
        for (auto *button : buttons)
            result = qMax(result, qMax(button->minimumWidth(), button->minimumSizeHint().width()));
        return result;
    }

    void arrange(int count)
    {
        if (columns == count)
            return;
        columns = count;
        for (auto *button : buttons)
            grid->removeWidget(button);
        for (int i = 0; i <= 3; ++i)
            grid->setColumnStretch(i, i == columns ? 1 : 0);
        for (int i = 0; i < int(buttons.size()); ++i)
            grid->addWidget(buttons[i], i / columns, i % columns);
        updateGeometry();
    }

    std::array<QPushButton *, 3> buttons;
    QGridLayout *grid;
    int columns = 0;
};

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
    , m_connectButton(new QPushButton(tr("连接"), this))
    , m_disconnectButton(new QPushButton(tr("断开"), this))
    , m_requests(new QLabel(this))
    , m_exceptions(new QLabel(this))
    , m_diagnosticsState(new QLabel(this))
    , m_refreshDiagnosticsButton(new QPushButton(tr("读取 Modbus 诊断"), this))
    , m_detectorPanel(new DetectorPanel(this))
{
    qRegisterMetaType<DetectorTelemetry::Snapshot>();
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("maintenanceOverviewScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *page = new QWidget(scroll);
    page->setObjectName(QStringLiteral("maintenanceOverviewPage"));
    auto *panels = new QVBoxLayout(page);
    panels->setContentsMargins(20, 16, 20, 20);
    panels->setSpacing(12);
    scroll->setWidget(page);
    root->addWidget(scroll);

    panels->addWidget(FluentUI::title(tr("Modbus 维护"),"page",page));
    auto *connection = card(tr("连接"), QStringLiteral("maintenanceConnectionCard"), page);
    auto *detail = new DetailCards(page);
    auto *versions = card(tr("版本信息"), QStringLiteral("maintenanceVersionsCard"), detail);
    auto *diagnostics = card(tr("通信诊断"), QStringLiteral("maintenanceDiagnosticsCard"), detail);
    panels->addWidget(connection->parentWidget());
    detail->setCards(versions->parentWidget(), diagnostics->parentWidget());
    panels->addWidget(detail);
    panels->addWidget(m_detectorPanel);
    panels->addStretch(1);

    auto *restartButton = new DeviceRestartButton(this);
    m_connectButton->setProperty("primary", true);
    const int buttonWidth=qMax(96,restartButton->sizeHint().width()+12);
    for(auto *button : {m_connectButton,m_disconnectButton,static_cast<QPushButton *>(restartButton)}) {
        button->setMinimumSize(buttonWidth,34);
        button->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Preferred);
    }
    m_restartButton = restartButton;
    connect(m_restartButton, &DeviceRestartButton::restartRequested, this, [this](quint64 id) {
        if (m_connectionState != ConnectionState::Connected || !m_capable || m_socket.state() != QAbstractSocket::ConnectedState) {
            m_restartButton->finishRestartRequest(id);
            return;
        }
        m_restartRequestId = id;
        if (m_pending == Read::None)
            sendRead(Read::Restart);
    });
    m_connectButton->setObjectName(QStringLiteral("modbusUptimeConnect"));
    m_disconnectButton->setObjectName(QStringLiteral("modbusUptimeDisconnect"));
    m_value->setObjectName(QStringLiteral("modbusUptimeValue"));
    m_state->setObjectName(QStringLiteral("modbusUptimeState"));
    m_boardStatus->setObjectName(QStringLiteral("modbusBoardStatus"));
    m_boardFaults->setObjectName(QStringLiteral("modbusBoardFaults"));
    for (auto *label : {m_boardStatus, m_boardFaults})
        label->setWordWrap(true);
    clearBoardStatus();
    m_value->setText(QStringLiteral("—"));
    m_state->setTextFormat(Qt::PlainText);
    m_state->setWordWrap(true);
    auto stateFont = m_state->font();
    stateFont.setWeight(QFont::DemiBold);
    m_state->setFont(stateFont);
    m_disconnectButton->setEnabled(false);
    auto *status = new QHBoxLayout;
    status->addWidget(m_state);
    status->addStretch();
    connection->addRow(tr("通信状态"), status);
    connection->addRow(tr("运行时间（秒）"), m_value);
    connection->addRow(tr("板卡状态（CCU 快照）"), m_boardStatus);
    connection->addRow(tr("板卡故障（CCU 快照）"), m_boardFaults);
    connection->addRow(new MaintenanceCommands(
        {m_connectButton, m_disconnectButton, restartButton}, connection->parentWidget()));

    versions->addRow(tr("应用固件"), m_appVersion);
    m_bootVersion->setObjectName(QStringLiteral("modbusBootVersion"));
    versions->addRow(tr("Bootloader"), m_bootVersion);
    auto *desktopVersion = new QLabel(QCoreApplication::applicationVersion(), this);
    desktopVersion->setObjectName(QStringLiteral("modbusDesktopVersion"));
    versions->addRow(tr("本地上位机"), desktopVersion);

    m_requests->setObjectName(QStringLiteral("modbusDiagnosticsRequests"));
    m_exceptions->setObjectName(QStringLiteral("modbusDiagnosticsExceptions"));
    m_diagnosticsState->setObjectName(QStringLiteral("modbusDiagnosticsState"));
    m_diagnosticsState->setWordWrap(true);
    m_refreshDiagnosticsButton->setObjectName(QStringLiteral("modbusDiagnosticsRefresh"));
    resetDiagnostics(tr("未连接"));
    m_refreshDiagnosticsButton->setEnabled(false);
    diagnostics->addRow(tr("诊断状态"), m_diagnosticsState);
    diagnostics->addRow(tr("已接收请求"), m_requests);
    diagnostics->addRow(tr("异常响应"), m_exceptions);
    auto *diagnosticAction = new QHBoxLayout;
    m_refreshDiagnosticsButton->setMinimumHeight(32);
    diagnosticAction->addWidget(m_refreshDiagnosticsButton);
    diagnosticAction->addStretch();
    diagnostics->addRow(diagnosticAction);
    QWidget::setTabOrder(m_connectButton, m_disconnectButton);
    QWidget::setTabOrder(m_disconnectButton, restartButton);
    QWidget::setTabOrder(restartButton, m_refreshDiagnosticsButton);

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
        m_telemetryUnsupported = m_detectorNext = false;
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
    connect(&m_pollTimer, &QTimer::timeout, this, [this] { sendRead(m_detectorNext && !m_telemetryUnsupported ? Read::Detectors : Read::Uptime); });
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        if (m_pending == Read::Restart) {
            stopConnection(tr("未收到重启应答，请重新连接确认设备状态"));
            return;
        }
        if (m_connectionState == ConnectionState::Connecting)
            handleConnectionLoss(tr("连接超时"));
        else if (m_connectionState == ConnectionState::Connected && m_pending != Read::None)
            handleConnectionLoss(m_pending == Read::Diagnostics ? tr("诊断读取超时") : tr("读取超时"));
    });
}

int ModbusUptimeWidget::displayCount() const { return m_detectorPanel->displayCount(); }
void ModbusUptimeWidget::setDisplayCount(int count) { m_detectorPanel->setDisplayCount(count); }

ModbusUptimeWidget::~ModbusUptimeWidget()
{
    disconnect(&m_socket, nullptr, this, nullptr);
    m_socket.abort();
}

void ModbusUptimeWidget::startConnection()
{
    if (m_connectionState != ConnectionState::Idle)
        return;
    if (!m_session.tryAcquire(m_address, m_port)) {
        m_state->setText(tr("维护口正忙，未连接。请等待设备配置完成或断开其他监控。"));
        return;
    }
    m_hadConnection = false;
    m_probeSupported = true;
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
    if (m_pending == Read::Restart) {
        stopConnection(tr("重启结果未确认，请重新连接检查设备状态"));
        return;
    }
    // Legacy firmware can close or ignore the optional capability request.
    // Do not repeat it on automatic reconnects; keep the button unavailable.
    if (m_pending == Read::Capability)
        m_probeSupported = false;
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

ModbusReadTags::Block ModbusUptimeWidget::readBlock(Read read) const
{
    return read == Read::Detectors ? DetectorBlock : read == Read::Versions ? Tags::Versions
         : read == Read::Diagnostics ? Tags::Diagnostics
         : m_uptimeOnly ? Tags::LegacyUptime : Tags::Board;
}

void ModbusUptimeWidget::sendRead(Read read)
{
    if (m_connectionState != ConnectionState::Connected || m_pending != Read::None || m_socket.state() != QAbstractSocket::ConnectedState)
        return;

    const bool diagnostics = read == Read::Diagnostics;
    QByteArray request;
    if (read == Read::Uptime || read == Read::Detectors || read == Read::Versions || diagnostics) {
        const auto adu = Tags::request(readBlock(read), UnitId);
        request = QByteArray(adu.data(), static_cast<int>(adu.size()));
    }
    if (read == Read::Capability)
        request = QByteArray::fromHex("000000000006010303100001");
    else if (read == Read::Restart) {
        if (!m_capable || !m_restartRequestId)
            return;
        request = QByteArray::fromHex("000000000006010603100001");
        m_capable = false;
        m_restartButton->setRestartAvailable(false);
    }
    if (request.isEmpty())
        return;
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

    if (m_pending == Read::Capability || m_pending == Read::Restart) {
        receiveRestartOperation();
        return;
    }
    m_response += m_socket.read(MaxResponseSize + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const bool diagnostics = m_pending == Read::Diagnostics;
    const bool detector = m_pending == Read::Detectors;
    const bool versions = m_pending == Read::Versions;
    const auto block = readBlock(m_pending);
    const int dataBytes = block.payloadBytes();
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
        if (length != normalLength || octet(m_response, 7) != 3 || octet(m_response, 8) != dataBytes) {
            stopConnection(tr("版本响应格式错误，数据失效"));
            return;
        }
        if (word(m_response, Tags::VersionFormat.responseIndex(block)) != 1) {
            m_appVersion->setText(tr("版本格式不支持"));
            m_bootVersion->setText(tr("未报告"));
            return;
        }
        m_appVersion->setText(QString::number(word(m_response, Tags::ApplicationVersion.responseIndex(block))));
        if (word(m_response, Tags::VersionFlags.responseIndex(block)) & 1)
            m_bootVersion->setText(QStringLiteral("%1.%2.%3").arg(word(m_response, Tags::BootMajor.responseIndex(block)))
                                   .arg(word(m_response, Tags::BootMinor.responseIndex(block))).arg(word(m_response, Tags::BootPatch.responseIndex(block))));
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
        } else if (detector) {
            m_telemetryUnsupported = code == 0x02;
            m_detectorNext = false;
            invalidateDetectors(m_telemetryUnsupported ? tr("当前固件未提供探测器数据")
                                                       : tr("探测器读取失败（0x%1）").arg(code, 2, 16, QLatin1Char('0')));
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
        m_requests->setText(QString::number(dword(m_response, Tags::RequestCount.responseIndex(block))));
        m_exceptions->setText(QString::number(dword(m_response, Tags::ExceptionCount.responseIndex(block))));
        m_diagnosticsState->setText(tr("诊断快照（手动读取，非实时）"));
    } else if (detector) {
        m_detectorNext = false;
        const auto snapshot = DetectorTelemetry::decode(m_response.mid(Tags::ResponsePayloadIndex), QDateTime::currentDateTimeUtc());
        if (snapshot) {
            m_detectorPanel->present(*snapshot);
            m_detectorStreamActive = true;
            emit detectorSnapshotReceived(*snapshot);
        } else {
            invalidateDetectors(tr("探测器数据格式不匹配"));
        }
    } else {
        m_detectorNext = true;
        m_retryIndex = 0;
        const quint32 seconds = dword(m_response, Tags::UptimeSeconds.responseIndex(block));
        if (m_uptimeOnly) {
            for (auto *label : {m_boardStatus, m_boardFaults})
                label->setText(tr("旧版固件不支持"));
        } else {
            const quint16 status = word(m_response, Tags::BoardStatus.responseIndex(block));
            const quint16 faults = word(m_response, Tags::BoardFaults.responseIndex(block));
            m_boardStatus->setText(status & SnapshotValid
                ? summary(status, {tr("一级报警"), tr("二级报警"), tr("阀门开启")}, tr("未报告报警或开阀"))
                : tr("未知（尚无快照）"));
            m_boardFaults->setText(faults & SnapshotValid
                ? summary(faults, {tr("总线开路"), tr("BMS 通信超时"), tr("压力故障"), tr("动作故障"),
                                  tr("反馈故障"), tr("CCU 离线"), tr("CCU 发送故障"), tr("CCU 接收故障"),
                                  tr("CCU 校验故障")}, tr("快照未报告故障"))
                : tr("未知（尚无快照）"));
        }
        m_value->setText(QString::number(seconds));
        m_state->setText(tr("在线，数据有效"));
    }
    m_pending = Read::None;
    m_deadline.stop();
    if (!diagnostics && !detector && !m_versionRead) {
        m_versionRead = true;
        sendRead(Read::Versions);
        return;
    }
    if (m_restartRequestId && m_capable) {
        sendRead(Read::Restart);
        return;
    }
    if (!diagnostics && m_probeSupported) {
        sendRead(Read::Capability);
        return;
    }
    m_refreshDiagnosticsButton->setEnabled(true);
}

void ModbusUptimeWidget::resetSocket()
{
    finishRestart();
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
    invalidateDetectors(tr("连接已断开"));
    m_socket.abort();
}

void ModbusUptimeWidget::stopConnection(const QString &status)
{
    m_connectionState = ConnectionState::Idle;
    m_retryTimer.stop();
    resetSocket();
    m_session.release();
    m_value->setText(QStringLiteral("—"));
    m_state->setText(status);
    m_connectButton->setEnabled(true);
    m_disconnectButton->setEnabled(false);
}

void ModbusUptimeWidget::clearBoardStatus()
{
    for (auto *label : {m_boardStatus, m_boardFaults})
        label->setText(QStringLiteral("—"));
}

void ModbusUptimeWidget::resetDiagnostics(const QString &status)
{
    m_requests->setText(QStringLiteral("—"));
    m_exceptions->setText(QStringLiteral("—"));
    m_diagnosticsState->setText(status);
}

void ModbusUptimeWidget::receiveRestartOperation()
{
    m_response += m_socket.read(MaxResponseSize + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const quint16 length = word(m_response, 4);
    const bool restart = m_pending == Read::Restart;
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
        m_pending = Read::None;
        m_refreshDiagnosticsButton->setEnabled(true);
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
        octet(m_response, 8) == 2) {
        m_pending = Read::None;
        m_refreshDiagnosticsButton->setEnabled(true);
        m_deadline.stop();
        const auto availability = word(m_response, 9);
        m_capable = availability == 1;
        if (availability > 1)
            m_probeSupported = false;
        if (!m_capable)
            finishRestart();
        else {
            m_restartButton->setRestartAvailable(true);
            if (m_restartRequestId)
                sendRead(Read::Restart);
        }
        return;
    }
    stopConnection(tr("Modbus 数据格式错误，数据失效"));
}

void ModbusUptimeWidget::finishRestart()
{
    m_capable = false;
    m_restartButton->setRestartAvailable(false);
    if (m_restartRequestId)
        m_restartButton->finishRestartRequest(m_restartRequestId);
    m_restartRequestId = 0;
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
