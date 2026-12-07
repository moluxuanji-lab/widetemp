// SPDX-License-Identifier: GPL-3.0-or-later
#include "detectorpanel.h"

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
#include <QScrollArea>
#include <QSettings>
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

const auto SettingsKey = QStringLiteral("modbus/detectorDisplayCount");
const auto Unavailable = QStringLiteral("—");

QSettings detectorSettings()
{
    return QSettings(QSettings::IniFormat, QSettings::UserScope,
                     QStringLiteral("widetemp"), QStringLiteral("czxmhxt"));
}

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
    , m_state(new QLabel(tr("未连接"), this))
    , m_detector(new QComboBox(this))
    , m_field(new QComboBox(this))
    , m_trend(new DetectorTrendPlot(this))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *summary = new QHBoxLayout;
    m_state->setObjectName(QStringLiteral("modbusDetectorState"));
    m_state->setWordWrap(true);
    summary->addWidget(new QLabel(tr("探测器数据"), this));
    auto *openSettings = new QPushButton(tr("设置"), this);
    openSettings->setObjectName(QStringLiteral("modbusDetectorSettings"));
    summary->addWidget(openSettings);
    summary->addWidget(m_state);
    summary->addStretch();
    layout->addLayout(summary);

    auto *settings = new QDialog(this);
    settings->setObjectName(QStringLiteral("modbusDetectorSettingsDialog"));
    settings->setWindowTitle(tr("探测器设置"));
    auto *settingsForm = new QFormLayout(settings);
    auto *cardCount = new QSpinBox(settings);
    cardCount->setObjectName(QStringLiteral("modbusDetectorDisplayCount"));
    cardCount->setRange(1, DetectorTelemetry::MaxDetectors);
    bool settingOk = false;
    const int count = detectorSettings().value(SettingsKey, DetectorTelemetry::MaxDetectors).toInt(&settingOk);
    cardCount->setValue(settingOk ? count : DetectorTelemetry::MaxDetectors);
    settingsForm->addRow(tr("探测器数量"), cardCount);
    settingsForm->addRow(new QLabel(tr("仅调整本机显示的卡片数量。"), settings));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, settings);
    buttons->button(QDialogButtonBox::Close)->setText(tr("关闭"));
    settingsForm->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, settings, &QDialog::close);
    connect(openSettings, &QPushButton::clicked, settings, &QDialog::open);

    auto *cards = new QWidget;
    auto *grid = new QGridLayout(cards);
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setMinimumHeight(140);
    for (int i = 0; i < DetectorTelemetry::MaxDetectors; ++i) {
        const int number = i + 1;
        auto *group = new QGroupBox(tr("探测器 %1").arg(number), cards);
        group->setObjectName(QStringLiteral("detectorCard%1").arg(number));
        auto *form = new QFormLayout(group);
        auto add = [&](const QString &label, const QString &name) {
            auto *value = new QLabel(Unavailable, group);
            value->setObjectName(QStringLiteral("detector%1%2").arg(number).arg(name));
            form->addRow(label, value);
            return value;
        };
        auto &card = m_cards[static_cast<size_t>(i)];
        card.box = group;
        card.link = add(tr("探测器链路"), QStringLiteral("Link"));
        card.temperature = add(tr("温度（℃）"), QStringLiteral("Temperature"));
        card.smoke = add(tr("烟雾（mg/m³）"), QStringLiteral("Smoke"));
        card.co = add(tr("CO（ppm）"), QStringLiteral("Co"));
        card.fault = add(tr("自报故障码"), QStringLiteral("Fault"));
        grid->addWidget(group, i / 2, i % 2);
        group->setVisible(i < cardCount->value());
        m_detector->addItem(tr("探测器 %1").arg(number), i);
    }
    scroll->setWidget(cards);
    layout->addWidget(scroll, 1);

    auto *select = new QGridLayout;
    select->addWidget(new QLabel(tr("实时曲线"), this), 0, 0);
    select->addWidget(m_detector, 0, 1);
    m_detector->setObjectName(QStringLiteral("modbusTrendDetector"));
    m_field->setObjectName(QStringLiteral("modbusTrendField"));
    m_field->addItem(tr("温度（℃）"), int(Field::Temperature));
    m_field->addItem(tr("烟雾（mg/m³）"), int(Field::Smoke));
    m_field->addItem(tr("CO（ppm）"), int(Field::Co));
    m_field->addItem(tr("自报故障位码（十进制）"), int(Field::Fault));
    select->addWidget(m_field, 1, 1);
    auto *axisNote = new QLabel(tr("横轴：PC 接收时刻"), this);
    axisNote->setWordWrap(true);
    select->addWidget(axisNote, 1, 0);
    select->setColumnStretch(1, 1);
    layout->addLayout(select);
    layout->addWidget(m_trend);

    connect(cardCount, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int visible) {
        for (int i = 0; i < DetectorTelemetry::MaxDetectors; ++i)
            m_cards[static_cast<size_t>(i)].box->setVisible(i < visible);
        detectorSettings().setValue(SettingsKey, visible);
    });
    connect(m_detector, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this] { updateTrendSelection(); });
    connect(m_field, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this] { updateTrendSelection(); });
    updateTrendSelection();
    updateCards(nullptr);
}

void DetectorPanel::updateCards(const Snapshot *snapshot)
{
    for (int i = 0; i < DetectorTelemetry::MaxDetectors; ++i) {
        auto &card = m_cards[static_cast<size_t>(i)];
        const Reading empty;
        const auto &reading = snapshot && i < snapshot->detectorCount
            ? snapshot->detectors[static_cast<size_t>(i)] : empty;
        switch (reading.link) {
        case LinkState::Unknown:
            card.link->setText(snapshot ? tr("固件未提供此槽") : tr("未知"));
            break;
        case LinkState::Online:
            card.link->setText(reading.hasSample ? tr("在线") : tr("在线，暂无有效帧"));
            break;
        case LinkState::Offline:
            card.link->setText(tr("离线／未响应"));
            break;
        case LinkState::Masked:
            card.link->setText(tr("板端已屏蔽"));
            break;
        }

        const auto measurement = [&](Field field) {
            if (const auto value = reading.value(field))
                return QString::number(*value);
            return reading.hasSample ? tr("—（对应传感器自报故障）") : Unavailable;
        };
        card.temperature->setText(measurement(Field::Temperature));
        card.smoke->setText(measurement(Field::Smoke));
        card.co->setText(measurement(Field::Co));
        const auto faultBits = reading.value(Field::Fault);
        if (!faultBits)
            card.fault->setText(Unavailable);
        else if (*faultBits == 0)
            card.fault->setText(tr("0x00（无自报故障）"));
        else
            card.fault->setText(QStringLiteral("0x%1").arg(*faultBits, 2, 16, QLatin1Char('0')));
    }
}

void DetectorPanel::present(const Snapshot &snapshot)
{
    m_state->setText(tr("收到快照（%1）").arg(snapshot.receivedUtc.toLocalTime().time().toString(QStringLiteral("HH:mm:ss"))));
    updateCards(&snapshot);
    m_trend->add({snapshot.receivedUtc, snapshot});
}

void DetectorPanel::setUnavailable(const QString &reason, const QDateTime &gapAtUtc)
{
    m_state->setText(reason);
    updateCards(nullptr);
    if (gapAtUtc.isValid())
        m_trend->add({gapAtUtc, std::nullopt});
}

void DetectorPanel::updateTrendSelection()
{
    m_trend->select(m_detector->currentData().toInt(), static_cast<Field>(m_field->currentData().toInt()),
                    m_field->currentText());
}
