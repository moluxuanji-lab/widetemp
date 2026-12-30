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
QFormLayout *detailRows()
{
    auto *rows = new QFormLayout;
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setRowWrapPolicy(QFormLayout::WrapLongRows);
    rows->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    rows->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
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

}

ModbusUptimeWidget::ModbusUptimeWidget(QWidget *parent, QHostAddress address, quint16 port)
    : QWidget(parent)
    , m_client(address, port)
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
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("maintenanceOverviewScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *page = new QWidget(scroll);
    page->setObjectName(QStringLiteral("maintenanceOverviewPage"));
    page->setMaximumWidth(FluentUI::WidePageMaxWidth);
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
    auto *board = new QBoxLayout(QBoxLayout::TopToBottom);
    auto connectionLabels = std::make_shared<std::array<QLabel *, 4>>();
    auto versionLabels = std::make_shared<std::array<QLabel *, 2>>();
    const auto updateSummaryLayout = [page, panels, summary, board, connection, versions, connectionLabels, versionLabels] {
        const int edge = page->width()<330 ? 6 : page->width()<600 ? 16 : page->width()<896 ? 20 : 24;
        panels->setContentsMargins(edge, 12, edge, edge);
        const bool wide = page->width()-2*edge >= 720;
        const auto direction = wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
        // Leave room for a full IPv4 address and port even on the smallest viewport.
        const bool compact = page->width() - 2*edge < page->fontMetrics().horizontalAdvance(
            tr("运行时间（秒）255.255.255.255:65535")) + 64;
        for (auto *rows : {connection, versions}) {
            rows->setRowWrapPolicy(compact ? QFormLayout::WrapAllRows : QFormLayout::WrapLongRows);
            rows->setVerticalSpacing(compact ? 3 : 8);
        }
        summary->setDirection(direction);
        board->setDirection(direction);
        board->setSpacing(wide ? 12 : 8);
        board->setStretch(0, wide ? 3 : 0);
        board->setStretch(1, wide ? 2 : 0);
        summary->setSpacing(wide ? 12 : 7);
        summary->setStretch(0, wide ? 3 : 0);
        summary->setStretch(1, wide ? 2 : 0);
        if ((*connectionLabels)[2] && (*versionLabels)[1]) {
            (*connectionLabels)[2]->setMinimumWidth((*connectionLabels)[1]->sizeHint().width());
            (*connectionLabels)[3]->setMinimumWidth(wide ? (*versionLabels)[1]->sizeHint().width()
                                                        : (*connectionLabels)[1]->sizeHint().width());
        }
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
    m_configPanel = new DeviceConfigDraftWidget(m_client, page);
    connect(m_configPanel, &DeviceConfigDraftWidget::alarmThresholdsChanged,
            this, &ModbusUptimeWidget::alarmThresholdsChanged);
    panels->addWidget(m_configPanel);
    panels->addWidget(m_detectorPanel);
    panels->addStretch(1);

    auto *restartButton = new DeviceRestartButton(this);
    auto *factoryRestoreButton = new DeviceFactoryRestoreButton(this);
    m_connectButton->setProperty("primary", true);
    factoryRestoreButton->setProperty("destructive", true);
    const int buttonWidth=qMax(96, qMax(restartButton->sizeHint().width()+12,
                                        factoryRestoreButton->sizeHint().width()+12));
    for(auto *button : {m_connectButton,m_disconnectButton,static_cast<QPushButton *>(restartButton),
                        static_cast<QPushButton *>(factoryRestoreButton)}) {
        button->setMinimumSize(buttonWidth,FluentUI::ControlHeight);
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
    m_factoryRestoreButton = factoryRestoreButton;
    connect(m_factoryRestoreButton, &DeviceFactoryRestoreButton::confirmationFocusHandoffRequested,
            this, handoffCommandFocus);
    m_connectButton->setObjectName(QStringLiteral("modbusUptimeConnect"));
    m_disconnectButton->setObjectName(QStringLiteral("modbusUptimeDisconnect"));
    m_value->setObjectName(QStringLiteral("modbusUptimeValue"));
    m_state->setObjectName(QStringLiteral("modbusUptimeState"));
    m_boardStatus->setObjectName(QStringLiteral("modbusBoardStatus"));
    m_boardFaults->setObjectName(QStringLiteral("modbusBoardFaults"));
    for (auto *label : {m_boardStatus, m_boardFaults})
        label->setWordWrap(true);
    m_boardStatus->setText(QStringLiteral("–"));
    m_boardFaults->setText(QStringLiteral("–"));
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
    status->insertWidget(0, FluentUI::title(tr("连接"), "card", connectionCard));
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
    for (auto *label : *connectionLabels)
        label->setProperty("tone", "muted");
    for (auto *value : {m_targetState, m_value, m_appVersion, m_bootVersion, m_boardStatus, m_boardFaults}) {
        value->setProperty("connectionValue", true);
        value->setProperty("tone", "muted");
    }
    connection->addRow((*connectionLabels)[0], m_targetState);
    connection->addRow((*connectionLabels)[1], m_value);
    auto *statusRows = detailRows();
    auto *faultRows = detailRows();
    statusRows->addRow((*connectionLabels)[2], m_boardStatus);
    faultRows->addRow((*connectionLabels)[3], m_boardFaults);
    board->addLayout(statusRows, 3);
    board->addLayout(faultRows, 2);
    connectionLayout->addLayout(board);
    connectionLayout->addWidget(new MaintenanceCommands(
        {m_connectButton, m_disconnectButton, restartButton, factoryRestoreButton},
        connectionCard));

    m_appVersion->setObjectName(QStringLiteral("modbusAppVersion"));
    *versionLabels = {
        new QLabel(tr("应用固件"), connectionCard),
        new QLabel(tr("Bootloader"), connectionCard),
    };
    for (auto *label : *versionLabels)
        label->setProperty("tone", "muted");
    versions->addRow((*versionLabels)[0], m_appVersion);
    m_bootVersion->setObjectName(QStringLiteral("modbusBootVersion"));
    versions->addRow((*versionLabels)[1], m_bootVersion);
    updateSummaryLayout();

    QWidget::setTabOrder(m_connectButton, m_disconnectButton);
    QWidget::setTabOrder(m_disconnectButton, restartButton);
    QWidget::setTabOrder(restartButton, factoryRestoreButton);

    bindClient();
    refreshMaintenanceTarget();
}

void ModbusUptimeWidget::bindClient()
{
    using Client = ModbusMaintenanceClient;
    connect(m_connectButton, &QPushButton::clicked, &m_client, &Client::startConnection);
    connect(m_disconnectButton, &QPushButton::clicked, &m_client, &Client::disconnectDevice);
    connect(m_restartButton, &DeviceRestartButton::restartRequested, &m_client, &Client::requestRestart);
    connect(m_factoryRestoreButton, &DeviceFactoryRestoreButton::factoryRestoreRequested,
            &m_client, &Client::requestFactoryRestore);
    connect(&m_client, &Client::configurationFinished, this, &ModbusUptimeWidget::configurationFinished);
    connect(&m_client, &Client::configurationReady, m_configPanel, &DeviceConfigDraftWidget::setConnected);
    connect(&m_client, &Client::configurationEndpoint, m_configPanel, &DeviceConfigDraftWidget::setEndpoint);
    connect(m_configPanel, &DeviceConfigDraftWidget::detectorCountChanged, this, [this](int count) {
        m_detectorPanel->showDetectors(count ? count : DetectorTelemetry::MaxDetectors);
        emit detectorCountChanged(count);
    });
    connect(&m_client, &Client::detectorsUpdated, this, [this](const DetectorTelemetry::Snapshot &data) {
        emit detectorCountChanged(data.detectorCount);
    });
    const auto restoreCount = [this] {
        m_detectorPanel->showDetectors(cachedDetectorCount());
        emit detectorCountChanged(cachedDetectorCount());
    };
    connect(&m_client, &Client::activeChanged, m_detectorPanel, &DetectorPanel::setSessionActive);
    connect(&m_client, &Client::resetDetectorCache, m_detectorPanel, &DetectorPanel::resetReadoutCache);
    connect(&m_client, &Client::resetDetectorCache, this, restoreCount);
    connect(&m_client, &Client::detectorsUpdated, m_detectorPanel, &DetectorPanel::present);
    connect(&m_client, &Client::detectorsUnavailable, m_detectorPanel, &DetectorPanel::setUnavailable);
    connect(&m_client, &Client::detectorsUnavailable, this, [restoreCount](const QString &, bool disconnected) {
        if (disconnected) restoreCount();
    });
    connect(&m_client, &Client::restartFinished, m_restartButton, &DeviceRestartButton::finishRestartRequest);
    connect(&m_client, &Client::factoryRestoreFinished, m_factoryRestoreButton,
            &DeviceFactoryRestoreButton::finishFactoryRestoreRequest);
    connect(&m_client, &Client::sessionStarted, m_restartButton, &DeviceRestartButton::setTargetAddress);
    connect(&m_client, &Client::sessionStarted, m_factoryRestoreButton, &DeviceFactoryRestoreButton::setTargetAddress);
    connect(&m_client, &Client::restartAvailable, this, [this](bool available) {
        if (!available)
            keepCommandFocus(m_restartButton, m_disconnectButton);
        m_restartButton->setRestartAvailable(available);
    });
    connect(&m_client, &Client::factoryRestoreAvailable, this, [this](bool available) {
        if (!available)
            keepCommandFocus(m_factoryRestoreButton, m_disconnectButton);
        m_factoryRestoreButton->setFactoryRestoreAvailable(available);
    });
    connect(&m_client, &Client::activeChanged, this, [this](bool active) {
        auto *enabled = active ? m_disconnectButton : m_connectButton;
        auto *disabled = active ? m_connectButton : m_disconnectButton;
        enabled->setEnabled(true);
        keepCommandFocus(disabled, enabled);
        if (!active) {
            keepCommandFocus(m_restartButton, enabled);
            keepCommandFocus(m_factoryRestoreButton, enabled);
        }
        disabled->setEnabled(false);
    });
    connect(&m_client, &Client::statusChanged, this, [this](const QString &status, const QString &detail) {
        m_state->setText(status);
        const bool online = status == Client::tr("在线");
        if ((m_state->property("tone") == QStringLiteral("ok")) != online) {
            m_state->setProperty("tone", online ? QStringLiteral("ok") : QStringLiteral("muted"));
            m_state->style()->unpolish(m_state);
            m_state->style()->polish(m_state);
        }
        m_state->setToolTip(detail);
        m_state->setAccessibleDescription(detail.isEmpty() ? tr("通信状态") : detail);
    });
    const auto setReadingTone = [](QLabel *label, const QString &text) {
        const QString tone = (text.isEmpty() || text == QStringLiteral("–") || text == QStringLiteral("—"))
            ? QStringLiteral("muted") : QStringLiteral("normal");
        if (label->property("tone").toString() == tone) return;
        label->setProperty("tone", tone);
        label->style()->unpolish(label);
        label->style()->polish(label);
    };
    connect(&m_client, &Client::uptimeChanged, m_value, [this, setReadingTone](const QString &text) {
        m_value->setText(text);
        setReadingTone(m_value, text);
    });
    connect(&m_client, &Client::targetChanged, m_targetState, [this, setReadingTone](const QString &text) {
        m_targetState->setText(text);
        setReadingTone(m_targetState, text);
    });
    connect(&m_client, &Client::applicationVersionChanged, m_appVersion, [this, setReadingTone](const QString &text) {
        m_appVersion->setText(text);
        setReadingTone(m_appVersion, text);
    });
    connect(&m_client, &Client::bootVersionChanged, m_bootVersion, [this, setReadingTone](const QString &text) {
        m_bootVersion->setText(text);
        setReadingTone(m_bootVersion, text);
    });
    const auto presentState = [](QLabel *label, const QString &text, Client::Indicator state) {
        label->setText(text);
        const QString tone = state == Client::Indicator::Unknown ? QStringLiteral("muted") :
            state == Client::Indicator::Normal ? QStringLiteral("ok") : QStringLiteral("danger");
        if (label->property("tone").toString() == tone) return;
        label->setProperty("tone", tone);
        label->style()->unpolish(label);
        label->style()->polish(label);
    };
    connect(&m_client, &Client::boardStatusChanged, this, [=](const QString &text, Client::Indicator state) {
        presentState(m_boardStatus, text, state);
    });
    connect(&m_client, &Client::boardFaultsChanged, this, [=](const QString &text, Client::Indicator state) {
        presentState(m_boardFaults, text, state);
    });
}

int ModbusUptimeWidget::cachedDetectorCount() const
{
    return m_configPanel->cachedCount();
}

void ModbusUptimeWidget::refreshMaintenanceTarget()
{
    m_client.refreshMaintenanceTarget();
}

void ModbusUptimeWidget::setReadoutUnits(const DetectorReadoutStyle::Units &units)
{
    m_detectorPanel->setReadoutUnits(units);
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
