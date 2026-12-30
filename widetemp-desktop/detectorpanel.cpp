// SPDX-License-Identifier: GPL-3.0-or-later
#include "detectorpanel.h"
#include "detectorcardview.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>
#include <array>

namespace {
using DetectorTelemetry::Field;
using DetectorTelemetry::LinkState;
using DetectorTelemetry::Snapshot;

constexpr std::array<Field,3> Metrics{Field::Temperature,Field::Smoke,Field::Co};
} // namespace

DetectorPanel::DetectorPanel(QWidget *parent)
    : QWidget(parent)
    , m_grid(new DetectorCards::Grid(this))
    , m_state(new QLabel(tr("未连接"), this))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *summary = new QHBoxLayout;
    m_state->setObjectName(QStringLiteral("modbusDetectorState"));
    m_state->setWordWrap(false);
    m_state->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    auto *heading = FluentUI::title(tr("探测器数据"), "card", this);
    heading->setWordWrap(false);
    summary->addWidget(heading);
    summary->addStretch(1);
    summary->addWidget(m_state);
    layout->addLayout(summary);

    m_emptyHint = new QLabel(tr("尚未连接控制器，点击上方「连接」后将自动读取八路探测器实时数据。"), this);
    m_emptyHint->setObjectName(QStringLiteral("detectorEmptyHint"));
    m_emptyHint->setProperty("emptyHint", true);
    m_emptyHint->setWordWrap(true);
    layout->addWidget(m_emptyHint);

    for (int i=0; i<DetectorTelemetry::MaxDetectors; ++i) {
        m_cards[i]=new DetectorCards::Card(i+1,m_grid);
        m_grid->addCard(m_cards[i]);
    }
    m_grid->setCount(m_displayCount);
    layout->addWidget(m_grid);

    setReadoutUnits(DetectorReadoutStyle::saved());
    updateCards(nullptr);
}

void DetectorPanel::setReadoutUnits(const DetectorReadoutStyle::Units &units)
{
    for (auto *card:m_cards)
        card->showUnits(units);
}

void DetectorPanel::showDetectors(int count)
{
    if (count < 1 || count > DetectorTelemetry::MaxDetectors || count == m_displayCount)
        return;
    m_displayCount = count;
    m_grid->setCount(count);
}

void DetectorPanel::resetReadoutCache()
{
    showDetectors(DetectorTelemetry::MaxDetectors);
    m_lastKnown={};
    m_state->setText(m_sessionActive ? tr("等待读取探测器") : tr("未连接"));
    updateCards(nullptr);
}

void DetectorPanel::setSessionActive(bool active)
{
    m_sessionActive = active;
    m_emptyHint->setVisible(!active);
    if (active)
        m_state->setText(tr("等待读取探测器"));
}

void DetectorPanel::updateCards(const Snapshot *snapshot, bool disconnected)
{
    using namespace DetectorCards;

    for (int i=0; i<DetectorTelemetry::MaxDetectors; ++i) {
        State state;
        auto &known=m_lastKnown[i];
        if (snapshot && i>=snapshot->detectorCount) {
            known={};
            state.link=Link::Missing;
        } else if (snapshot) {
            const auto &reading=snapshot->detectors[i];
            if (reading.link==LinkState::Masked) {
                known={};
                state.link=Link::Masked;
            } else if (reading.link==LinkState::Offline) {
                state.link=Link::Offline;
            } else if (reading.link==LinkState::Online) {
                state.link=Link::Online;
                state.current=reading.hasSample;
                // An offline/unknown slot can return with a different probe,
                // even while the controller's connection remained open.
                if (!known.continuouslyOnline) known={};
                for (int field=0;field<3;++field) {
                    state.values[field]=reading.value(Metrics[field]);
                    state.faults[field]=reading.metricFault(Metrics[field]);
                    if (state.values[field]) known.values[field]=state.values[field];
                    if (state.faults[field]) known.faults[field]=state.faults[field];
                }
            }
        } else if (disconnected) {
            state.link=Link::Offline;
        }
        known.continuouslyOnline=state.link==Link::Online;
        if (state.link==Link::Offline) {
            state.values=known.values;
            state.faults=known.faults;
        }
        // v1 has no detector alarm data. Never substitute CCU aggregate alarm
        // bits or estimate a level from the three detector readouts.
        m_cards[i]->showState(state);
    }
}

void DetectorPanel::present(const Snapshot &snapshot)
{
    m_emptyHint->hide();
    m_state->setText(tr("快照时间（%1）").arg(snapshot.receivedUtc.toLocalTime().time().toString(QStringLiteral("HH:mm:ss"))));
    // The validated snapshot reports the active range, including any
    // confirmed alarm whose exclusion is deferred by the controller.
    updateCards(&snapshot);
    showDetectors(snapshot.detectorCount);
}

void DetectorPanel::setUnavailable(const QString &reason, bool disconnected)
{
    if (disconnected)
        showDetectors(DetectorTelemetry::MaxDetectors);
    m_emptyHint->setVisible(disconnected && !m_sessionActive);
    m_state->setText(reason);
    updateCards(nullptr,disconnected);
}
