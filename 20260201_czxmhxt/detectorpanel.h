// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DETECTORPANEL_H
#define DETECTORPANEL_H

#include "detectortelemetry.h"

#include <QWidget>
#include <array>

class QComboBox;
class QLabel;
class QSpinBox;
class DetectorTrendPlot;

class DetectorPanel : public QWidget
{
    Q_OBJECT

public:
    explicit DetectorPanel(QWidget *parent = nullptr);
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
    };
    void updateCards(const DetectorTelemetry::Snapshot *snapshot);
    void updateTrendSelection();

    std::array<Card, DetectorTelemetry::MaxDetectors> m_cards{};
    QLabel *m_state;
    QSpinBox *m_cardCount;
    QComboBox *m_detector;
    QComboBox *m_field;
    DetectorTrendPlot *m_trend;
};

#endif
