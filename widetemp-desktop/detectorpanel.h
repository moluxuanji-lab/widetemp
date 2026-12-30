// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DETECTORPANEL_H
#define DETECTORPANEL_H

#include "detectortelemetry.h"
#include "detectorreadoutstyle.h"

#include <QWidget>
#include <array>

class QLabel;
namespace DetectorCards { class Card; class Grid; }

class DetectorPanel : public QWidget
{
    Q_OBJECT

public:
    explicit DetectorPanel(QWidget *parent = nullptr);
    void setReadoutUnits(const DetectorReadoutStyle::Units &units);
    void present(const DetectorTelemetry::Snapshot &snapshot);
    void setUnavailable(const QString &reason, bool disconnected = false);
    void resetReadoutCache();
    void setSessionActive(bool active);
    void showDetectors(int count);

private:
    struct Memory {
        bool continuouslyOnline = false;
        std::array<std::optional<int>,3> values{};
        std::array<std::optional<bool>,3> faults{};
    };
    void updateCards(const DetectorTelemetry::Snapshot *snapshot, bool disconnected = false);

    std::array<DetectorCards::Card *, DetectorTelemetry::MaxDetectors> m_cards{};
    std::array<Memory, DetectorTelemetry::MaxDetectors> m_lastKnown{};
    DetectorCards::Grid *m_grid;
    int m_displayCount = DetectorTelemetry::MaxDetectors;
    QLabel *m_state;
    QLabel *m_emptyHint = nullptr;
    bool m_sessionActive = false;
};

#endif
