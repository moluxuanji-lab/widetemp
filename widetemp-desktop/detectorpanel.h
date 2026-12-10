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

class DetectorPanel : public QWidget
{
    Q_OBJECT

public:
    explicit DetectorPanel(QWidget *parent = nullptr);
    int displayCount() const { return m_displayCount; }
    void setDisplayCount(int count);
    void setReadoutUnits(const DetectorReadoutStyle::Units &units);
    void present(const DetectorTelemetry::Snapshot &snapshot);
    void setUnavailable(const QString &reason, const QDateTime &gapAtUtc = {});

private:
    struct Card {
        QWidget *box;
        QLabel *link;
        QLabel *temperature;
        QLabel *smoke;
        QLabel *co;
        QLabel *fault;
        std::array<QLabel *,DetectorReadoutStyle::Count> unitCaptions;
    };
    void updateCards(const DetectorTelemetry::Snapshot *snapshot);
    void updateTrendSelection();

    std::array<Card, DetectorTelemetry::MaxDetectors> m_cards{};
    int m_displayCount = 32;
    QLabel *m_state;
    QComboBox *m_detector;
    QComboBox *m_field;
    DetectorTrendPlot *m_trend;
};

#endif
