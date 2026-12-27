// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"
#include "deviceconfigdraftwidget.h"
#include "devicerestartbutton.h"
#include "devicefactoryrestorebutton.h"
#include "detectorpanel.h"
#include "modbusreadtags.h"
#include "fluentui.h"

#include <array>
#include <memory>
#include <utility>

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
// The board needs about 11 s after reset. A silent network permits
// attempts at 0, 4, 8 and 12 s without extending the per-attempt timeout.
constexpr int StartupWindowMs = 15000;
constexpr int StartupRetryMs = 1000;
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

QFormLayout *detailRows()
{
    auto *rows = new QFormLayout;
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setRowWrapPolicy(QFormLayout::WrapLongRows);
    rows->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    rows->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
    rows->setVerticalSpacing(7);
    rows->setHorizontalSpacing(14);
    return rows;
}

// Reflow the existing commands without changing their size, order, or connections.
class MaintenanceCommands final : public QWidget
{
public:
    explicit MaintenanceCommands(std::array<QPushButton *, 4> buttons, QWidget *parent)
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
        // The widest individual action, not the full-row arrangement, is
        // this container's minimum width. It can shrink and reflow.
        return QSize(commandWidth(), grid->minimumSize().height());
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        const int unit = commandWidth() + grid->horizontalSpacing();
        const int slotsAvailable = (event->size().width() + grid->horizontalSpacing()) / unit;
        arrange(slotsAvailable >= 4 ? 4 : slotsAvailable >= 2 ? 2 : 1);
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
        for (int i = 0; i <= 4; ++i)
            grid->setColumnStretch(i, i == columns ? 1 : 0);
        for (int i = 0; i < int(buttons.size()); ++i)
            grid->addWidget(buttons[i], i / columns, i % columns);
        updateGeometry();
    }

    std::array<QPushButton *, 4> buttons;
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
QString formatApplicationVersion(quint16 raw)
{
    return QStringLiteral("%1.%2.%3")
        .arg(raw / 10000u)
        .arg((raw / 100u) % 100u)
        .arg(raw % 100u);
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
    , m_fixedAddress(address)
    , m_port(port)
    , m_value(new QLabel(this))
    , m_state(new QLabel(tr("未连接"), this))
    , m_targetState(new QLabel(this))
    , m_appVersion(new QLabel(QStringLiteral("–"), this))
    , m_bootVersion(new QLabel(QStringLiteral("–"), this))
    , m_boardStatus(new QLabel(this))
    , m_boardFaults(new QLabel(this))
    , m_connectButton(new QPushButton(tr("连接"), this))
    , m_disconnectButton(new QPushButton(tr("断开"), this))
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

    panels->addWidget(FluentUI::title(tr("设备连接"),"page",page));
    auto *connectionCard = new QFrame(page);
    connectionCard->setObjectName(QStringLiteral("maintenanceConnectionCard"));
    connectionCard->setProperty("maintenanceCard", true);
    auto *connectionLayout = new QVBoxLayout(connectionCard);
    connectionLayout->setContentsMargins(16, 13, 16, 15);
    connectionLayout->setSpacing(10);
    auto *summary = new QBoxLayout(QBoxLayout::TopToBottom);
    summary->setSpacing(7);
    auto *connection = detailRows();
    auto *versions = detailRows();
    summary->addLayout(connection);
    summary->addLayout(versions);
    connectionLayout->addLayout(summary);
    panels->addWidget(connectionCard);
    auto connectionLabels = std::make_shared<std::array<QLabel *, 4>>();
    auto versionLabels = std::make_shared<std::array<QLabel *, 2>>();
    const auto updateSummaryLayout = [page, panels, summary, connectionLabels, versionLabels] {
        const int edge = page->width()<600 ? 16 : page->width()<896 ? 20 : 24;
        panels->setContentsMargins(edge, 12, edge, edge);
        const bool wide = page->width()-2*edge >= 720;
        summary->setDirection(wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        summary->setSpacing(wide ? 12 : 7);
        summary->setStretch(0, wide ? 3 : 0);
        summary->setStretch(1, wide ? 2 : 0);
        int maxLabelWidth = 0;
        if (!wide) {
            for (auto *label : *connectionLabels) {
                if (label) maxLabelWidth = qMax(maxLabelWidth, label->sizeHint().width());
            }
        }
        for (auto *label : *versionLabels) {
            if (label) label->setMinimumWidth(wide ? 0 : maxLabelWidth);
        }
    };
    new FluentUI::ResizeObserver(page, updateSummaryLayout);
    m_configPanel = new DeviceConfigDraftWidget(*this, page);
    connect(m_configPanel, &DeviceConfigDraftWidget::alarmThresholdsChanged,
            this, &ModbusUptimeWidget::alarmThresholdsChanged);
    panels->addWidget(m_configPanel);
    panels->addWidget(m_detectorPanel);
    panels->addStretch(1);

    auto *restartButton = new DeviceRestartButton(this);
    auto *factoryRestoreButton = new DeviceFactoryRestoreButton(this);
    m_connectButton->setProperty("primary", true);
    const int buttonWidth=qMax(96, qMax(restartButton->sizeHint().width()+12,
                                        factoryRestoreButton->sizeHint().width()+12));
    for(auto *button : {m_connectButton,m_disconnectButton,static_cast<QPushButton *>(restartButton),
                        static_cast<QPushButton *>(factoryRestoreButton)}) {
        button->setMinimumSize(buttonWidth,34);
        button->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Preferred);
    }
    m_restartButton = restartButton;
    const auto handoffCommandFocus = [this] {
        if (isVisible() && m_disconnectButton->isEnabled())
            m_disconnectButton->setFocus(Qt::OtherFocusReason);
        // QMessageBox's window-modal dismissal can restore its old focus
        // after finished() runs. Repeat the handoff once after dismissal
        // on this active page.
        QTimer::singleShot(0, this, [this] {
            if (!isVisible() || !window()->isActiveWindow())
                return;
            if (m_disconnectButton->isEnabled())
                m_disconnectButton->setFocus(Qt::OtherFocusReason);
            else if (m_connectButton->isEnabled())
                m_connectButton->setFocus(Qt::OtherFocusReason);
        });
    };
    connect(m_restartButton, &DeviceRestartButton::confirmationFocusHandoffRequested,
            this, handoffCommandFocus);
    connect(m_restartButton, &DeviceRestartButton::restartRequested, this, [this](quint64 id) {
        if (m_config || m_connectionState != ConnectionState::Connected || !m_capable ||
            m_socket.state() != QAbstractSocket::ConnectedState || !restartTargetMatches() ||
            m_factoryRestoreRequestId != 0 || m_pending == Read::FactoryRestore) {
            m_restartButton->finishRestartRequest(id);
            refreshMaintenanceTarget();
            return;
        }
        m_restartRequestId = id;
        refreshMaintenanceTarget();
        if (m_pending == Read::None)
            sendRead(Read::Restart);
    });
    m_factoryRestoreButton = factoryRestoreButton;
    connect(m_factoryRestoreButton, &DeviceFactoryRestoreButton::confirmationFocusHandoffRequested,
            this, handoffCommandFocus);
    connect(m_factoryRestoreButton, &DeviceFactoryRestoreButton::factoryRestoreRequested,
            this, [this](quint64 id) {
        if (m_config || m_connectionState != ConnectionState::Connected || !m_factoryCapable ||
            m_socket.state() != QAbstractSocket::ConnectedState || !restartTargetMatches() ||
            m_restartRequestId != 0 || m_pending == Read::Restart) {
            m_factoryRestoreButton->finishFactoryRestoreRequest(id);
            refreshMaintenanceTarget();
            return;
        }
        m_factoryRestoreRequestId = id;
        refreshMaintenanceTarget();
        if (m_pending == Read::None)
            sendRead(Read::FactoryRestore);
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
    m_value->setText(QStringLiteral("–"));
    m_state->setTextFormat(Qt::PlainText);
    m_state->setWordWrap(true);
    auto stateFont = m_state->font();
    stateFont.setWeight(QFont::DemiBold);
    m_state->setFont(stateFont);
    m_disconnectButton->setEnabled(false);
    auto *status = new QHBoxLayout;
    status->addWidget(m_state);
    status->addStretch();
    m_state->setAccessibleDescription(tr("通信状态"));
    status->insertWidget(0, heading(tr("连接"), 2, connectionCard));
    connectionLayout->insertLayout(0, status);
    m_targetState->setObjectName(QStringLiteral("modbusMaintenanceTarget"));
    m_targetState->setTextFormat(Qt::PlainText);
    m_targetState->setWordWrap(true);
    *connectionLabels = {
        new QLabel(tr("连接目标"), connectionCard),
        new QLabel(tr("运行时间（秒）"), connectionCard),
        new QLabel(tr("板卡状态"), connectionCard),
        new QLabel(tr("板卡故障"), connectionCard),
    };
    connection->addRow((*connectionLabels)[0], m_targetState);
    refreshMaintenanceTarget();
    connection->addRow((*connectionLabels)[1], m_value);
    auto *board = new QGridLayout;
    board->setHorizontalSpacing(12);
    board->addWidget((*connectionLabels)[2], 0, 0, Qt::AlignTop);
    board->addWidget(m_boardStatus, 0, 1, Qt::AlignTop);
    board->addWidget((*connectionLabels)[3], 0, 2, Qt::AlignTop);
    board->addWidget(m_boardFaults, 0, 3, Qt::AlignTop);
    board->setColumnStretch(1, 3);
    board->setColumnStretch(3, 2);
    connectionLayout->addLayout(board);
    connectionLayout->addWidget(new MaintenanceCommands(
        {m_connectButton, m_disconnectButton, restartButton, factoryRestoreButton},
        connectionCard));

    m_appVersion->setObjectName(QStringLiteral("modbusAppVersion"));
    *versionLabels = {
        new QLabel(tr("应用固件"), connectionCard),
        new QLabel(tr("Bootloader"), connectionCard),
    };
    versions->addRow((*versionLabels)[0], m_appVersion);
    m_bootVersion->setObjectName(QStringLiteral("modbusBootVersion"));
    versions->addRow((*versionLabels)[1], m_bootVersion);
    updateSummaryLayout();

    QWidget::setTabOrder(m_connectButton, m_disconnectButton);
    QWidget::setTabOrder(m_disconnectButton, restartButton);
    QWidget::setTabOrder(restartButton, factoryRestoreButton);

    m_socket.setReadBufferSize(MaxResponseSize + 1);
    m_pollTimer.setInterval(PollIntervalMs);
    m_deadline.setSingleShot(true);
    m_startupDeadline.setSingleShot(true);
    m_startupDeadline.setTimerType(Qt::PreciseTimer);
    connect(&m_startupDeadline, &QTimer::timeout, this, [this] {
        QString detail = m_startupFailure;
        if (m_connectionState == ConnectionState::Connecting)
            detail = tr("尚未建立 TCP 连接");
        else if (m_connectionState == ConnectionState::Connected)
            detail = tr("TCP 已连接，未收到有效的首次读数");
        stopConnection(tr("连接超时，请重试"), tr("等待板卡上线超时（%1 秒）。%2，请检查设备和网络后手动重试")
                           .arg(StartupWindowMs / 1000).arg(detail));
    });
    m_retryTimer.setSingleShot(true);
    m_retryTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_retryTimer, &QTimer::timeout, this, [this] {
        if (m_connectionState == ConnectionState::RetryWait)
            connectSocket();
    });

    connect(m_connectButton, &QPushButton::clicked, this, &ModbusUptimeWidget::startConnection);
    connect(m_disconnectButton, &QPushButton::clicked, this, [this] { stopConnection(tr("已断开")); });
    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        if (m_connectionState != ConnectionState::Connecting)
            return;
        m_connectionState = ConnectionState::Connected;
        // A new TCP socket may point at a replacement behind the same IP.
        // No detector identity is exposed by the v1 payload.
        m_detectorPanel->resetReadoutCache();
        m_hadConnection = true;
        m_uptimeOnly = false;
        m_telemetryUnsupported = m_detectorNext = false;
        m_deadline.stop();
        setConnectionStatus(tr("读取中"), tr("已连接，等待读取"));
        m_pollTimer.start();
        sendRead(Read::Uptime);
    });
    connect(&m_socket, &QTcpSocket::disconnected, this, [this] {
        if (m_connectionState == ConnectionState::Connected)
            handleConnectionLoss(tr("连接中断"));
    });
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    connect(&m_socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
#else
    connect(&m_socket, QOverload<QAbstractSocket::SocketError>::of(&QTcpSocket::error), this, [this](QAbstractSocket::SocketError) {
#endif
        if (m_connectionState == ConnectionState::Connecting)
            handleConnectionLoss(tr("连接失败：%1").arg(m_socket.errorString()));
        else if (m_connectionState == ConnectionState::Connected)
            handleConnectionLoss(tr("连接中断：%1").arg(m_socket.errorString()));
    });
    connect(&m_socket, &QTcpSocket::readyRead, this, [this] {
        if (m_config && !m_config->begin) {
            // The callback may finish and release the exchange during this call.
            const auto receive=m_config->receive;
            receive();
            return;
        }
        receiveRead();
        beginConfigIfIdle();
    });
    connect(&m_pollTimer, &QTimer::timeout, this, [this] { sendRead(m_detectorNext && !m_telemetryUnsupported ? Read::Detectors : Read::Uptime); });
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        if (m_pending == Read::Restart) {
            stopConnection(tr("重启未确认，请重连"), tr("未收到重启应答，请重连确认设备状态"));
            return;
        }
        if (m_pending == Read::FactoryRestore) {
            stopConnection(tr("恢复未确认，请重连"), tr("未收到恢复出厂固件应答，请重连确认设备状态"));
            return;
        }
        if (m_connectionState == ConnectionState::Connecting)
            handleConnectionLoss(tr("连接超时"));
        else if (m_connectionState == ConnectionState::Connected && m_pending != Read::None)
            handleConnectionLoss(tr("读取超时"));
    });
}

int ModbusUptimeWidget::displayCount() const { return m_detectorPanel->displayCount(); }
void ModbusUptimeWidget::reloadDisplayCount() { m_detectorPanel->reloadDisplayCount(); }
void ModbusUptimeWidget::setDisplayCount(int count) { m_detectorPanel->setDisplayCount(count); }
void ModbusUptimeWidget::setReadoutUnits(const DetectorReadoutStyle::Units &units)
{
    m_detectorPanel->setReadoutUnits(units);
}

ModbusUptimeWidget::~ModbusUptimeWidget()
{
    m_sessionReady = false;
    m_configPanel->setConnected(false);
    cancelConfig();
    disconnect(&m_socket, nullptr, this, nullptr);
    m_socket.abort();
}

bool ModbusUptimeWidget::canConfigure() const
{
    return m_sessionReady && restartTargetMatches() && m_connectionState==ConnectionState::Connected
        && m_socket.state()==QAbstractSocket::ConnectedState && !m_config
        && !m_restartRequestId && !m_factoryRestoreRequestId
        && m_pending!=Read::Restart && m_pending!=Read::FactoryRestore;
}

void ModbusUptimeWidget::submitConfig(QObject *context, ModbusConfigExchange exchange)
{
    m_config=std::move(exchange);
    m_configDestroyed=connect(context,&QObject::destroyed,this,[this] {
        finishConfig(bool(m_config->begin)); // No request in flight if still queued.
    });
    m_pollTimer.stop();
    refreshMaintenanceTarget();
    beginConfigIfIdle();
}

void ModbusUptimeWidget::beginConfigIfIdle()
{
    if (m_pending!=Read::None || !m_config || !m_config->begin) return;
    m_beforeConfig=m_state->text();
    setConnectionStatus(tr("配置中"), tr("配置通信中，监控轮询已暂停"));
    auto begin=std::exchange(m_config->begin,{});
    begin();
}

void ModbusUptimeWidget::finishConfig(bool synchronized)
{
    if (!m_config) return;
    disconnect(m_configDestroyed);
    const bool started=!m_config->begin;
    m_config.reset();
    if (!synchronized) {
        // A late response must never be consumed by the next monitor request.
        handleConnectionLoss(tr("配置通信中断"));
        return;
    }
    if (started) setConnectionStatus(m_beforeConfig);
    refreshMaintenanceTarget();
    m_pollTimer.start();
}

void ModbusUptimeWidget::cancelConfig()
{
    disconnect(m_configDestroyed);
    auto exchange=std::exchange(m_config,{});
    if (exchange) exchange->failed();
}

void ModbusUptimeWidget::startConnection()
{
    if (m_connectionState != ConnectionState::Idle)
        return;
    const auto target = requestedAddress();
    if (!m_session.tryAcquire(target, m_port)) {
        setConnectionStatus(tr("维护口忙"), tr("维护口忙，未连接。请稍后重试。"));
        return;
    }
    // Reconnects keep their original target until the user disconnects.
    m_detectorPanel->resetReadoutCache();
    m_sessionAddress = target;
    m_restartButton->setTargetAddress(m_sessionAddress.toString());
    m_factoryRestoreButton->setTargetAddress(m_sessionAddress.toString());
    m_hadConnection = false;
    // One budget per click, including retry waits and the first valid read.
    m_startupDeadline.start(StartupWindowMs);
    m_probeSupported = true;
    m_factoryProbeRejected = false;
    m_factoryCapable = false;
    m_retryIndex = 0;
    m_disconnectButton->setEnabled(true);
    keepCommandFocus(m_connectButton, m_disconnectButton);
    m_connectButton->setEnabled(false);
    connectSocket();
}

void ModbusUptimeWidget::connectSocket()
{
    m_factoryProbeSupported = !m_factoryProbeRejected;
    m_connectionState = ConnectionState::Connecting;
    refreshMaintenanceTarget();
    setConnectionStatus(m_hadConnection ? tr("重连中") : tr("连接中"),
                        m_hadConnection ? tr("正在重连，数据失效")
                                        : tr("等待板卡上线（最多 %1 秒）").arg(StartupWindowMs / 1000));
    m_value->setText(QStringLiteral("–"));
    m_deadline.start(ConnectTimeoutMs);
    m_socket.connectToHost(m_sessionAddress, m_port);
}

void ModbusUptimeWidget::handleConnectionLoss(const QString &reason)
{
    if (m_pending == Read::Restart) {
        stopConnection(tr("重启未确认，请重连"), tr("重启结果未确认，请重新连接检查设备状态"));
        return;
    }
    if (m_pending == Read::FactoryRestore) {
        stopConnection(tr("恢复未确认，请重连"), tr("恢复出厂固件结果未确认，请重新连接检查设备状态"));
        return;
    }
    // Legacy firmware can close or ignore the optional capability request.
    // Do not repeat it on automatic reconnects; keep the button unavailable.
    if (m_pending == Read::Capability)
        m_probeSupported = false;
    if (m_pending == Read::FactoryCapability)
        m_factoryProbeRejected = true;
    if (m_startupDeadline.isActive())
        m_startupFailure = reason;

    const int delayMs = m_hadConnection ? RetryDelayMs[m_retryIndex] : StartupRetryMs;
    if (m_hadConnection && m_retryIndex < static_cast<int>(RetryDelayMs.size()) - 1)
        ++m_retryIndex;
    m_connectionState = ConnectionState::RetryWait;
    resetSocket();
    m_value->setText(QStringLiteral("–"));
    const auto cause = reason.section(QChar(0xff1a), 0, 0);
    const auto retry = m_hadConnection ? tr("%1 秒后重连") : tr("%1 秒后重试");
    setConnectionStatus(tr("%1，%2").arg(cause, retry.arg(delayMs / 1000)),
                        m_hadConnection ? tr("%1，数据失效").arg(reason) : reason);
    m_retryTimer.start(delayMs);
}

ModbusReadTags::Block ModbusUptimeWidget::readBlock(Read read) const
{
    return read == Read::Detectors ? DetectorBlock : read == Read::Versions ? Tags::Versions
         : m_uptimeOnly ? Tags::LegacyUptime : Tags::Board;
}

void ModbusUptimeWidget::sendRead(Read read)
{
    if ((m_config && !m_config->begin) || m_connectionState != ConnectionState::Connected || m_pending != Read::None || m_socket.state() != QAbstractSocket::ConnectedState)
        return;

    QByteArray request;
    if (read == Read::Uptime || read == Read::Detectors || read == Read::Versions) {
        const auto adu = Tags::request(readBlock(read), UnitId);
        request = QByteArray(adu.data(), static_cast<int>(adu.size()));
    }
    if (read == Read::Capability)
        request = QByteArray::fromHex("000000000006010303100001");
    else if (read == Read::FactoryCapability)
        request = QByteArray::fromHex("000000000006010303110001");
    else if (read == Read::Restart) {
        if (!restartTargetMatches()) {
            refreshMaintenanceTarget();
            return;
        }
        if (!m_capable || !m_restartRequestId)
            return;
        request = QByteArray::fromHex("000000000006010603100001");
        m_capable = false;
        keepCommandFocus(m_restartButton, m_disconnectButton);
        m_restartButton->setRestartAvailable(false);
    } else if (read == Read::FactoryRestore) {
        if (!restartTargetMatches()) {
            refreshMaintenanceTarget();
            return;
        }
        if (!m_factoryCapable || !m_factoryRestoreRequestId)
            return;
        request = QByteArray::fromHex("000000000006010603110001");
        m_factoryCapable = false;
        keepCommandFocus(m_factoryRestoreButton, m_disconnectButton);
        m_factoryRestoreButton->setFactoryRestoreAvailable(false);
    }
    if (request.isEmpty())
        return;
    nextTransaction();
    request[0] = static_cast<char>(m_transaction >> 8);
    request[1] = static_cast<char>(m_transaction);
    m_response.clear();
    m_pending = read;
    m_deadline.start(ReadTimeoutMs);
    if (m_socket.write(request) != request.size())
        handleConnectionLoss(tr("请求发送失败"));
}

void ModbusUptimeWidget::receiveRead()
{
    if (m_connectionState != ConnectionState::Connected)
        return;
    if (m_pending == Read::None) {
        stopConnection(tr("响应异常"), tr("收到非预期响应，数据失效"));
        return;
    }

    if (m_pending == Read::Capability || m_pending == Read::Restart ||
        m_pending == Read::FactoryCapability || m_pending == Read::FactoryRestore) {
        receiveRestartOperation();
        return;
    }
    m_response += m_socket.read(MaxResponseSize + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const bool detector = m_pending == Read::Detectors;
    const bool versions = m_pending == Read::Versions;
    const auto block = readBlock(m_pending);
    const int dataBytes = block.payloadBytes();
    const int normalLength = 3 + dataBytes;
    const quint16 length = word(m_response, 4);
    if (word(m_response, 0) != m_transaction || word(m_response, 2) != 0 ||
        octet(m_response, 6) != UnitId || (length != normalLength && length != 3) ||
        m_response.size() > 6 + length) {
        stopConnection(tr("响应不匹配"), tr("Modbus 响应不匹配，数据失效"));
        return;
    }
    if (m_response.size() < 6 + length)
        return;

    if (versions) {
        m_pending = Read::None;
        m_deadline.stop();
        if (length == 3 && octet(m_response, 7) == 0x83 && octet(m_response, 8) == 2) {
            m_appVersion->setText(tr("固件未提供版本"));
            m_bootVersion->setText(tr("未报告"));
            return;
        }
        if (length != normalLength || octet(m_response, 7) != 3 || octet(m_response, 8) != dataBytes) {
            stopConnection(tr("版本响应异常"), tr("版本响应格式错误，数据失效"));
            return;
        }
        if (word(m_response, Tags::VersionFormat.responseIndex(block)) != 1) {
            m_appVersion->setText(tr("版本格式不支持"));
            m_bootVersion->setText(tr("未报告"));
            return;
        }
        m_appVersion->setText(formatApplicationVersion(word(m_response, Tags::ApplicationVersion.responseIndex(block))));
        if (word(m_response, Tags::VersionFlags.responseIndex(block)) & 1)
            m_bootVersion->setText(QStringLiteral("%1.%2.%3").arg(word(m_response, Tags::BootMajor.responseIndex(block)))
                                   .arg(word(m_response, Tags::BootMinor.responseIndex(block))).arg(word(m_response, Tags::BootPatch.responseIndex(block))));
        else
            m_bootVersion->setText(tr("未报告"));
        return;
    }

    if (length == 3 && octet(m_response, 7) == 0x83) {
        const quint8 code = octet(m_response, 8);
        if (detector) {
            m_telemetryUnsupported = code == 0x02;
            m_detectorNext = false;
            invalidateDetectors(m_telemetryUnsupported ? tr("当前固件未提供探测器数据")
                                                       : tr("探测器读取失败（0x%1）").arg(code, 2, 16, QLatin1Char('0')));
            m_pending = Read::None;
            m_deadline.stop();
        } else if (!m_uptimeOnly && code == 2) {
            m_uptimeOnly = true;
            m_pending = Read::None;
            m_deadline.stop();
            clearBoardStatus();
            sendRead(Read::Uptime);
        } else {
            stopConnection(tr("Modbus 异常 0x%1").arg(code, 2, 16, QLatin1Char('0')));
        }
        return;
    }
    if (length != normalLength || octet(m_response, 7) != 3 || octet(m_response, 8) != dataBytes) {
        stopConnection(tr("数据格式错误"), tr("Modbus 数据格式错误，数据失效"));
        return;
    }

    if (detector) {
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
                ? summary(faults, {tr("总线开路"), tr("BMS 通信故障"), tr("压力故障"), tr("动作故障"),
                                  tr("反馈故障")}, tr("未报告故障"))
                : tr("未知（尚无快照）"));
        }
        m_startupDeadline.stop();
        m_sessionReady = true;
        m_configPanel->setConnected(restartTargetMatches());
        m_value->setText(QString::number(seconds));
        setConnectionStatus(tr("在线"));
    }
    m_pending = Read::None;
    m_deadline.stop();
    if (!detector && !m_versionRead) {
        m_versionRead = true;
        sendRead(Read::Versions);
        return;
    }
    if (m_config) return; // Hand the idle stream to the queued configuration request.
    if (m_restartRequestId && m_capable) {
        sendRead(Read::Restart);
        return;
    }
    if (m_factoryRestoreRequestId && m_factoryCapable) {
        sendRead(Read::FactoryRestore);
        return;
    }
    if (m_probeSupported) {
        sendRead(Read::Capability);
        return;
    }
    if (m_factoryProbeSupported) {
        m_factoryProbeSupported = false;
        sendRead(Read::FactoryCapability);
        return;
    }
}

void ModbusUptimeWidget::resetSocket()
{
    m_sessionReady = false;
    m_configPanel->setConnected(false);
    cancelConfig();
    finishRestart();
    finishFactoryRestore();
    m_pending = Read::None;
    m_pollTimer.stop();
    m_deadline.stop();
    m_response.clear();
    clearBoardStatus();
    m_versionRead = false;
    m_appVersion->setText(QStringLiteral("–"));
    m_bootVersion->setText(QStringLiteral("–"));
    invalidateDetectors(tr("连接已断开"),true);
    m_socket.abort();
}

void ModbusUptimeWidget::setConnectionStatus(const QString &status, const QString &detail)
{
    m_state->setText(status);
    m_state->setToolTip(detail);
    m_state->setAccessibleDescription(detail.isEmpty() ? tr("通信状态") : detail);
}

void ModbusUptimeWidget::stopConnection(const QString &status, const QString &detail)
{
    m_connectionState = ConnectionState::Idle;
    m_startupDeadline.stop();
    m_retryTimer.stop();
    m_connectButton->setEnabled(true);
    keepCommandFocus(m_disconnectButton, m_connectButton);
    keepCommandFocus(m_restartButton, m_connectButton);
    keepCommandFocus(m_factoryRestoreButton, m_connectButton);
    resetSocket();
    m_session.release();
    m_value->setText(QStringLiteral("–"));
    setConnectionStatus(status, detail);
    m_disconnectButton->setEnabled(false);
    refreshMaintenanceTarget();
}

QHostAddress ModbusUptimeWidget::requestedAddress() const
{
    return m_fixedAddress.isNull() ? WidetempMaintenance::savedAddress() : m_fixedAddress;
}

bool ModbusUptimeWidget::restartTargetMatches() const
{
    return !m_sessionAddress.isNull() && m_sessionAddress==requestedAddress();
}

void ModbusUptimeWidget::refreshMaintenanceTarget()
{
    const auto target=requestedAddress();
    const bool active=m_connectionState!=ConnectionState::Idle;
    if (!active && !m_sessionAddress.isNull() && m_sessionAddress!=target) {
        m_detectorPanel->resetReadoutCache();
        m_sessionAddress.clear();
    }
    const bool matches=active && m_sessionAddress==target;
    m_configPanel->setConnected(matches && m_sessionReady);
    if (active && !matches) {
        m_targetState->setText(tr("%1（当前会话）。请断开后连接 %2，才能重启。")
                                   .arg(m_sessionAddress.toString(),target.toString()));
        keepCommandFocus(m_restartButton, m_disconnectButton);
        m_restartButton->setRestartAvailable(false);
        keepCommandFocus(m_factoryRestoreButton, m_disconnectButton);
        m_factoryRestoreButton->setFactoryRestoreAvailable(false);
        if (m_restartRequestId && m_pending!=Read::Restart) {
            const auto queued=m_restartRequestId;
            m_restartRequestId=0;
            m_restartButton->finishRestartRequest(queued);
        }
        if (m_factoryRestoreRequestId && m_pending!=Read::FactoryRestore) {
            const auto queued=m_factoryRestoreRequestId;
            m_factoryRestoreRequestId=0;
            m_factoryRestoreButton->finishFactoryRestoreRequest(queued);
        }
    } else {
        m_targetState->setText(active ? target.toString() : QStringLiteral("–"));
        m_restartButton->setRestartAvailable(matches && !m_config && m_capable &&
                                             m_connectionState==ConnectionState::Connected &&
                                             m_factoryRestoreRequestId == 0 &&
                                             m_pending != Read::FactoryRestore);
        m_factoryRestoreButton->setFactoryRestoreAvailable(
            matches && !m_config && m_factoryCapable && m_connectionState==ConnectionState::Connected &&
            m_restartRequestId == 0 && m_pending != Read::Restart);
    }
}

void ModbusUptimeWidget::clearBoardStatus()
{
    for (auto *label : {m_boardStatus, m_boardFaults})
        label->setText(QStringLiteral("–"));
}

void ModbusUptimeWidget::receiveRestartOperation()
{
    m_response += m_socket.read(MaxResponseSize + 1 - m_response.size());
    if (m_response.size() < 7)
        return;
    const quint16 length = word(m_response, 4);
    const bool restart = m_pending == Read::Restart;
    const bool factoryRestore = m_pending == Read::FactoryRestore;
    const bool capability = m_pending == Read::Capability;
    const bool factoryCapability = m_pending == Read::FactoryCapability;
    const bool writeCommand = restart || factoryRestore;
    const quint8 function = writeCommand ? 6 : 3;
    if (word(m_response, 0) != m_transaction || word(m_response, 2) != 0 ||
        octet(m_response, 6) != UnitId || (length != 3 && length != (writeCommand ? 6 : 5)) ||
        m_response.size() > 6 + length) {
        stopConnection(tr("响应不匹配"), tr("Modbus 响应不匹配，数据失效"));
        return;
    }
    if (m_response.size() < 6 + length)
        return;

    if (length == 3 && octet(m_response, 7) == (function | 0x80)) {
        m_pending = Read::None;
        m_deadline.stop();
        if (restart) {
            finishRestart();
            refreshMaintenanceTarget();
            setConnectionStatus(tr("重启被拒绝"));
        } else if (factoryRestore) {
            finishFactoryRestore();
            refreshMaintenanceTarget();
            const auto code = octet(m_response, 8);
            setConnectionStatus(code == 6
                ? tr("设备忙，恢复未受理")
                : tr("恢复被拒绝（%1）").arg(code));
            sendRead(Read::FactoryCapability);
        } else if (capability) {
            m_probeSupported = false;
            if (m_config)
                return;
            if (m_factoryProbeSupported) {
                m_factoryProbeSupported = false;
                sendRead(Read::FactoryCapability);
            }
        } else if (factoryCapability) {
            m_factoryProbeRejected = true;
            m_factoryCapable = false;
            refreshMaintenanceTarget();
        }
        return;
    }
    if (restart && length == 6 && octet(m_response, 7) == 6 &&
        word(m_response, 8) == 0x0310 && word(m_response, 10) == 1) {
        stopConnection(tr("重启已受理，请重连"), tr("设备已接受重启请求，请重新连接确认"));
        return;
    }
    if (factoryRestore && length == 6 && octet(m_response, 7) == 6 &&
        word(m_response, 8) == 0x0311 && word(m_response, 10) == 1) {
        stopConnection(tr("恢复已受理，请重连"), tr("设备已接受恢复出厂固件请求，重启后由 Bootloader 恢复出厂固件；请重新连接确认"));
        return;
    }
    if (capability && length == 5 && octet(m_response, 7) == 3 &&
        octet(m_response, 8) == 2) {
        m_pending = Read::None;
        m_deadline.stop();
        const auto availability = word(m_response, 9);
        m_capable = availability == 1;
        if (availability > 1)
            m_probeSupported = false;
        if (!m_capable)
            finishRestart();
        refreshMaintenanceTarget();
        if (m_config)
            return;
        if (m_restartRequestId && m_capable)
            sendRead(Read::Restart);
        else if (m_factoryProbeSupported) {
            m_factoryProbeSupported = false;
            sendRead(Read::FactoryCapability);
        }
        return;
    }
    if (factoryCapability && length == 5 && octet(m_response, 7) == 3 &&
        octet(m_response, 8) == 2) {
        m_pending = Read::None;
        m_deadline.stop();
        const auto availability = word(m_response, 9);
        m_factoryCapable = availability == 1;
        if (!m_factoryCapable)
            finishFactoryRestore();
        refreshMaintenanceTarget();
        if (m_config)
            return;
        if (m_factoryRestoreRequestId && m_factoryCapable)
            sendRead(Read::FactoryRestore);
        else if (m_restartRequestId && m_capable)
            sendRead(Read::Restart);
        return;
    }
    stopConnection(tr("数据格式错误"), tr("Modbus 数据格式错误，数据失效"));
}

void ModbusUptimeWidget::keepCommandFocus(QWidget *disabling, QWidget *preferred)
{
    const bool ownsFocus = disabling && (disabling->hasFocus() || (window() && window()->focusWidget() == disabling));
    if (!ownsFocus)
        return;
    for (QWidget *candidate : {preferred, static_cast<QWidget *>(m_disconnectButton),
                               static_cast<QWidget *>(m_connectButton)}) {
        if (candidate && candidate != disabling && candidate->isEnabled()) {
            candidate->setFocus(Qt::OtherFocusReason);
            return;
        }
    }
}

void ModbusUptimeWidget::finishRestart()
{
    m_capable = false;
    keepCommandFocus(m_restartButton, m_disconnectButton);
    m_restartButton->setRestartAvailable(false);
    if (m_restartRequestId)
        m_restartButton->finishRestartRequest(m_restartRequestId);
    m_restartRequestId = 0;
}

void ModbusUptimeWidget::finishFactoryRestore()
{
    m_factoryCapable = false;
    keepCommandFocus(m_factoryRestoreButton, m_disconnectButton);
    m_factoryRestoreButton->setFactoryRestoreAvailable(false);
    if (m_factoryRestoreRequestId)
        m_factoryRestoreButton->finishFactoryRestoreRequest(m_factoryRestoreRequestId);
    m_factoryRestoreRequestId = 0;
}

void ModbusUptimeWidget::invalidateDetectors(const QString &reason, bool disconnected)
{
    const bool hadStream = m_detectorStreamActive;
    m_detectorStreamActive = false;
    const QDateTime atUtc = hadStream ? QDateTime::currentDateTimeUtc() : QDateTime{};
    m_detectorPanel->setUnavailable(reason, disconnected);
    if (hadStream)
        emit detectorStreamInterrupted(atUtc);
}
