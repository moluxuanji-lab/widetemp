// SPDX-License-Identifier: GPL-3.0-or-later
#include "detectorpanel.h"
#include "detectorcardview.h"
#include "localpreferences.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace {
using DetectorTelemetry::Field;
using DetectorTelemetry::LinkState;
using DetectorTelemetry::Reading;
using DetectorTelemetry::Snapshot;
using DetectorTelemetry::TrendSample;

constexpr std::array<Field,3> Metrics{Field::Temperature,Field::Smoke,Field::Co};

QString timeLabel(qint64 ms)
{
    return QDateTime::fromMSecsSinceEpoch(ms).time().toString(QStringLiteral("HH:mm:ss"));
}
} // namespace

class DetectorTrendPlot : public QWidget
{
public:
    explicit DetectorTrendPlot(QWidget *parent) : QWidget(parent)
    {
        setMinimumHeight(175);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    }

    void add(TrendSample sample)
    {
        m_samples.push_back(std::move(sample));
        if (m_samples.size() > DetectorTelemetry::TrendSampleLimit)
            m_samples.pop_front();
        update();
    }

    void select(int index, Field field, const QString &fieldLabel)
    {
        m_index = index;
        m_field = field;
        m_fieldLabel = fieldLabel;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), palette().base());
        p.setPen(palette().text().color());
        const auto segments = DetectorTelemetry::splitTrend(m_samples, m_index, m_field);
        if (segments.empty()) {
            p.drawText(rect(), Qt::AlignCenter, DetectorPanel::tr("暂无所选字段的有效数据"));
            return;
        }
        const QRectF area = rect().adjusted(48, 22, -12, -30);
        if (area.width() <= 1 || area.height() <= 1)
            return;

        const auto times = std::minmax_element(m_samples.begin(), m_samples.end(), [](const auto &a, const auto &b) {
            return a.receivedUtc < b.receivedUtc;
        });
        qint64 from = times.first->receivedUtc.toMSecsSinceEpoch();
        qint64 to = times.second->receivedUtc.toMSecsSinceEpoch();
        if (from == to) {
            from -= 500;
            to += 500;
        }
        int low = segments.front().front().value;
        int high = low;
        for (const auto &segment : segments)
            for (const auto &pt : segment) {
                low = std::min(low, pt.value);
                high = std::max(high, pt.value);
            }
        if (low == high) {
            --low;
            ++high;
        }
        const auto xy = [&](const DetectorTelemetry::TrendPoint &pt) {
            return QPointF(area.left() + area.width() * double(pt.receiveMs - from) / double(to - from),
                           area.bottom() - area.height() * double(pt.value - low) / double(high - low));
        };
        p.drawText(QPointF(area.left(), area.top() - 5), m_fieldLabel);
        p.drawText(QRectF(0, area.top(), area.left() - 4, 16),
                   Qt::AlignRight, QString::number(high));
        p.drawText(QRectF(0, area.bottom() - 16, area.left() - 4, 16),
                   Qt::AlignRight, QString::number(low));
        p.drawText(QRectF(area.left(), area.bottom() + 4, area.width(), 18),
                   Qt::AlignLeft, timeLabel(from));
        p.drawText(QRectF(area.left(), area.bottom() + 4, area.width(), 18),
                   Qt::AlignRight, timeLabel(to));
        p.setPen(palette().mid().color());
        p.drawRect(area);
        p.setPen(QPen(palette().highlight().color(), 2));
        for (const auto &segment : segments) {
            if (segment.size() == 1) {
                p.drawEllipse(xy(segment.front()), 2, 2);
                continue;
            }
            QPainterPath path(xy(segment.front()));
            for (size_t i = 1; i < segment.size(); ++i)
                path.lineTo(xy(segment[i]));
            p.drawPath(path);
        }
    }

private:
    std::deque<TrendSample> m_samples;
    int m_index = 0;
    Field m_field = Field::Temperature;
    QString m_fieldLabel;
};

DetectorPanel::DetectorPanel(QWidget *parent)
    : QWidget(parent)
    , m_grid(new DetectorCards::Grid(this))
    , m_state(new QLabel(tr("未连接"), this))
    , m_detector(new QComboBox(this))
    , m_field(new QComboBox(this))
    , m_trend(new DetectorTrendPlot(this))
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
    m_displayCount = LocalPreferences::detectorDisplayCount();

    for (int i=0; i<DetectorTelemetry::MaxDetectors; ++i) {
        const int number=i+1;
        m_cards[i]=new DetectorCards::Card(number,m_grid);
        m_grid->addCard(m_cards[i]);
        m_detector->addItem(tr("探测器 %1").arg(number),i);
    }
    m_grid->setCount(m_displayCount);
    layout->addWidget(m_grid);

    auto *select = new QGridLayout;
    auto *detectorLabel=new QLabel(tr("曲线探测器"),this);
    detectorLabel->setBuddy(m_detector);
    select->addWidget(detectorLabel,0,0);
    select->addWidget(m_detector, 0, 1);
    m_detector->setObjectName(QStringLiteral("modbusTrendDetector"));
    m_field->setObjectName(QStringLiteral("modbusTrendField"));
    m_field->addItem(tr("温度（℃）"), int(Field::Temperature));
    m_field->addItem(tr("烟雾（mg/m³）"), int(Field::Smoke));
    m_field->addItem(tr("CO（ppm）"), int(Field::Co));
    m_field->addItem(tr("自报故障位码（十进制）"), int(Field::Fault));
    auto *fieldLabel=new QLabel(tr("曲线字段"),this);
    fieldLabel->setBuddy(m_field);
    select->addWidget(fieldLabel,1,0);
    select->addWidget(m_field,1,1);
    auto *axisNote = new QLabel(tr("横轴：PC 接收时刻"), this);
    axisNote->setWordWrap(true);
    select->addWidget(axisNote,2,0,1,2);
    select->setColumnStretch(1, 1);
    layout->addLayout(select);
    layout->addWidget(m_trend);

    connect(m_detector, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this] { updateTrendSelection(); });
    connect(m_field, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this] { updateTrendSelection(); });
    setReadoutUnits(DetectorReadoutStyle::saved());
    updateCards(nullptr);
}

void DetectorPanel::setReadoutUnits(const DetectorReadoutStyle::Units &units)
{
    namespace Style=DetectorReadoutStyle;
    const std::array<QString,Style::Count> names{tr("温度"),tr("烟雾"),tr("CO")};
    for (auto *card:m_cards)
        card->showUnits(units);
    for (int i=0;i<Style::Count;++i) {
        const auto metric=static_cast<Style::Metric>(i);
        const auto title=tr("%1（%2）").arg(names[i],Style::label(metric,units[i]));
        m_field->setItemText(m_field->findData(int(Metrics[i])),title);
    }
    updateTrendSelection();
}

void DetectorPanel::setDisplayCount(int count)
{
    m_displayCount = LocalPreferences::saveDetectorDisplayCount(count);
    m_grid->setCount(m_displayCount);
}

void DetectorPanel::resetReadoutCache()
{
    m_lastKnown={};
    m_state->setText(tr("等待读取探测器"));
    updateCards(nullptr);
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
    m_state->setText(tr("快照时间（%1）").arg(snapshot.receivedUtc.toLocalTime().time().toString(QStringLiteral("HH:mm:ss"))));
    updateCards(&snapshot);
    m_trend->add({snapshot.receivedUtc, snapshot});
}

void DetectorPanel::setUnavailable(const QString &reason, const QDateTime &gapAtUtc, bool disconnected)
{
    m_state->setText(reason);
    updateCards(nullptr,disconnected);
    if (gapAtUtc.isValid())
        m_trend->add({gapAtUtc, std::nullopt});
}

void DetectorPanel::updateTrendSelection()
{
    m_trend->select(m_detector->currentData().toInt(), static_cast<Field>(m_field->currentData().toInt()),
                    m_field->currentText());
}
