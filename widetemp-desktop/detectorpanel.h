// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DETECTORPANEL_H
#define DETECTORPANEL_H

#include "detectortelemetry.h"
#include "detectorreadoutstyle.h"

#include <QWidget>
#include <array>

class QComboBox;
class QLabel;
class DetectorTrendPlot;
namespace DetectorCards { class Card; class Grid; }

class DetectorPanel : public QWidget
{
    Q_OBJECT

public:
    explicit DetectorPanel(QWidget *parent = nullptr);
    int displayCount() const { return m_displayCount; }
    void setDisplayCount(int count);
    void setReadoutUnits(const DetectorReadoutStyle::Units &units);
    void present(const DetectorTelemetry::Snapshot &snapshot);
    void setUnavailable(const QString &reason, const QDateTime &gapAtUtc = {}, bool disconnected = false);
    void resetReadoutCache();

private:
    struct Memory {
        bool continuouslyOnline = false;
        std::array<std::optional<int>,3> values{};
        std::array<std::optional<bool>,3> faults{};
    };
    void updateCards(const DetectorTelemetry::Snapshot *snapshot, bool disconnected = false);
    void updateTrendSelection();

    std::array<DetectorCards::Card *, DetectorTelemetry::MaxDetectors> m_cards{};
    std::array<Memory, DetectorTelemetry::MaxDetectors> m_lastKnown{};
    DetectorCards::Grid *m_grid;
    int m_displayCount = 32;
    QLabel *m_state;
    QComboBox *m_detector;
    QComboBox *m_field;
    DetectorTrendPlot *m_trend;
};

#endif
