#include "dialoghelper.h"
#include "fluentui.h"
#include "historywidget.h"

#if __has_include("detectortelemetry.h")
#include "detectortelemetry.h"
#endif

#include <QAbstractTableModel>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QItemSelectionModel>
#include <QMutex>
#include <QMutexLocker>
#include <QScrollBar>
#include <QSet>
#include <QStyle>
#include <QPushButton>
#include <QPainter>
#include <QPainterPath>
#include <QCoreApplication>
#include <QTabWidget>
#include <QTableView>
#include <QThread>
#include <QTimer>
#include <QTimeZone>
#include <QVBoxLayout>
#include <QWaitCondition>
#include <algorithm>
#include <cmath>
#include <utility>

class HistoryWriterWorker final : public QObject
{
    Q_OBJECT
    struct PendingBatch {
        QVector<History::LocalSample> rows;
        bool hasData = false;
        bool hasGap = false;
    };
public:
    explicit HistoryWriterWorker(QString path) : m_path(std::move(path)) {}

    void enqueue(QVector<History::LocalSample> batch)
    {
        if (batch.isEmpty())
            return;
        bool hasData = false;
        bool hasGap = false;
        for (const auto &row : batch) {
            if (row.streamGap)
                hasGap = true;
            else
                hasData = true;
        }
        bool schedule = false;
        {
            QMutexLocker lock(&m_mutex);
            m_pending.append(PendingBatch{std::move(batch), hasData, hasGap});
            if (!m_scheduled && !m_paused && !m_stopping) {
                m_scheduled = true;
                schedule = true;
            }
        }
        if (schedule)
            QMetaObject::invokeMethod(this, &HistoryWriterWorker::drain, Qt::QueuedConnection);
    }

    bool waitIdle(int timeoutMs)
    {
        QMutexLocker lock(&m_mutex);
        const auto deadline = QDateTime::currentMSecsSinceEpoch() + qMax(0, timeoutMs);
        while (!m_pending.isEmpty() || m_busy) {
            const qint64 remaining = deadline - QDateTime::currentMSecsSinceEpoch();
            if (remaining <= 0)
                return false;
            m_idle.wait(&m_mutex, static_cast<unsigned long>(remaining));
        }
        return true;
    }

    bool pause(int timeoutMs)
    {
        bool schedule = false;
        bool timedOut = false;
        {
            QMutexLocker lock(&m_mutex);
            m_paused = true;
            const auto deadline = QDateTime::currentMSecsSinceEpoch() + qMax(0, timeoutMs);
            while (m_busy) {
                const qint64 remaining = deadline - QDateTime::currentMSecsSinceEpoch();
                if (remaining <= 0) {
                    timedOut = true;
                    m_paused = false;
                    if (!m_pending.isEmpty() && !m_scheduled && !m_stopping) {
                        m_scheduled = true;
                        schedule = true;
                    }
                    break;
                }
                m_idle.wait(&m_mutex, static_cast<unsigned long>(remaining));
            }
        }
        if (schedule)
            QMetaObject::invokeMethod(this, &HistoryWriterWorker::drain, Qt::QueuedConnection);
        return !timedOut;
    }

    void resume()
    {
        bool schedule = false;
        {
            QMutexLocker lock(&m_mutex);
            if (!m_paused)
                return;
            m_paused = false;
            if (!m_pending.isEmpty() && !m_scheduled && !m_stopping) {
                m_scheduled = true;
                schedule = true;
            }
        }
        if (schedule)
            QMetaObject::invokeMethod(this, &HistoryWriterWorker::drain, Qt::QueuedConnection);
    }

    void requestStop()
    {
        QMutexLocker lock(&m_mutex);
        m_stopping = true;
        m_paused = false;
        m_idle.wakeAll();
    }

signals:
    void batchWritten(bool ok, int dataBatches, int gapBatches, bool lastEventWasGap,
                      const QString &error, quint64 lostRows);

private:
    void ensureStore()
    {
        if (!m_store)
            m_store = std::make_unique<History::LocalStore>(m_path);
    }

    void drain()
    {
        ensureStore();
        for (;;) {
            QVector<PendingBatch> groups;
            {
                QMutexLocker lock(&m_mutex);
                if (m_stopping || m_paused || m_pending.isEmpty()) {
                    m_busy = false;
                    m_scheduled = false;
                    m_idle.wakeAll();
                    return;
                }
                groups.swap(m_pending);
                m_busy = true;
            }
            QVector<History::LocalSample> batch;
            qsizetype rowCount = 0;
            for (const auto &group : std::as_const(groups))
                rowCount += group.rows.size();
            batch.reserve(rowCount);
            int dataBatches = 0;
            int gapBatches = 0;
            bool lastEventWasGap = false;
            for (auto &group : groups) {
                if (group.hasData)
                    ++dataBatches;
                if (group.hasGap)
                    ++gapBatches;
                for (auto &row : group.rows) {
                    lastEventWasGap = row.streamGap;
                    batch.push_back(std::move(row));
                }
            }
            QString error;
            bool ok = false;
            for (int attempt = 0; ; ++attempt) {
                error.clear();
                ok = m_store->isOpen() && m_store->appendBatch(batch, error);
                if (!m_store->isOpen())
                    error = m_store->openError();
                if (ok || !m_store->isOpen() || attempt >= 2)
                    break;
                QThread::msleep(100U << attempt);
            }
            if (!ok)
                m_lostRows += static_cast<quint64>(batch.size());
            emit batchWritten(ok, dataBatches, gapBatches, lastEventWasGap, error, m_lostRows);
        }
    }

    QString m_path;
    std::unique_ptr<History::LocalStore> m_store;
    QMutex m_mutex;
    QWaitCondition m_idle;
    QVector<PendingBatch> m_pending;
    quint64 m_lostRows = 0;
    bool m_scheduled = false;
    bool m_busy = false;
    bool m_paused = false;
    bool m_stopping = false;
};

namespace {
QString localOffsetLabel()
{
    const int offsetSec = QDateTime::currentDateTime().offsetFromUtc();
    const char sign = offsetSec < 0 ? '-' : '+';
    const int absSec = std::abs(offsetSec);
    return QStringLiteral("UTC%1%2:%3")
        .arg(sign)
        .arg(absSec / 3600, 2, 10, QLatin1Char('0'))
        .arg((absSec % 3600) / 60, 2, 10, QLatin1Char('0'));
}
} // namespace

class HistoryLocalTable final : public QAbstractTableModel {
public:
    explicit HistoryLocalTable(QObject *p) : QAbstractTableModel(p) {}
    int rowCount(const QModelIndex &parent) const override { return parent.isValid() ? 0 : int(rows.size()); }
    int columnCount(const QModelIndex &parent) const override { return parent.isValid() ? 0 : 7; }
    QVariant data(const QModelIndex &idx, int role) const override
    {
        if (!idx.isValid() || role != Qt::DisplayRole)
            return QVariant();
        const auto &row = rows.at(idx.row());
        if (idx.column() == 0)
            return row.observedAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        return QVariant(History::localFields(row).at(idx.column()));
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation == Qt::Horizontal && role == Qt::DisplayRole) {
            const QStringList names{tr("本地时间 (%1)").arg(localOffsetLabel()), tr("探测器"), tr("温度 (℃)"),
                tr("烟雾 (mg/m³)"), tr("CO (ppm)"), tr("状态码"), tr("状态说明")};
            return names.value(section);
        }
        return QAbstractTableModel::headerData(section, orientation, role);
    }
    void replace(QVector<History::LocalSample> data)
    {
        beginResetModel();
        rows = std::move(data);
        endResetModel();
    }
    QVector<History::LocalSample> rows;
};

class HistoryMcuTable final : public QAbstractTableModel {
public:
    explicit HistoryMcuTable(QObject *p) : QAbstractTableModel(p) {}
    int rowCount(const QModelIndex &parent) const override { return parent.isValid() ? 0 : int(rows.size()); }
    int columnCount(const QModelIndex &parent) const override { return parent.isValid() ? 0 : 4 + 2 * History::DetectorCount; }
    QVariant data(const QModelIndex &idx, int role) const override
    {
        return idx.isValid() && role == Qt::DisplayRole
            ? QVariant(History::mcuFields(rows.at(idx.row())).at(idx.column())) : QVariant();
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
            return QAbstractTableModel::headerData(section, orientation, role);
        if (section == 0) return tr("来源文件");
        if (section == 1) return tr("行号");
        if (section == 2) return tr("MCU 时间（无时区）");
        if (section == 3 + 2 * History::DetectorCount) return tr("BMS 温度原值");
        return (section % 2 == 1 ? tr("探测器 %1 温度原值") : tr("探测器 %1 烟雾原值"))
            .arg(1 + (section - 3) / 2);
    }
    void replace(QVector<History::McuRecord> data)
    {
        beginResetModel();
        rows = std::move(data);
        endResetModel();
    }
    QVector<History::McuRecord> rows;
};

#if __has_include("detectortelemetry.h")
class LiveTrendPlot final : public QWidget {
public:
    explicit LiveTrendPlot(QWidget *parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("modbusTrendPlot"));
        setMinimumHeight(220);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void add(DetectorTelemetry::TrendSample sample)
    {
        m_samples.push_back(std::move(sample));
        if (m_samples.size() > DetectorTelemetry::TrendSampleLimit)
            m_samples.pop_front();
        update();
    }

    void select(int index, DetectorTelemetry::Field field, const QString &fieldLabel)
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
            p.drawText(rect(), Qt::AlignCenter, QObject::tr("暂无所选字段的有效数据"));
            return;
        }
        const QRectF area = rect().adjusted(52, 24, -14, -30);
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
        p.drawText(QPointF(area.left(), 16), QObject::tr("探测器 %1 · %2").arg(m_index + 1).arg(m_fieldLabel));
        p.drawText(QRectF(0, area.top(), area.left() - 6, 16),
                   Qt::AlignRight, QString::number(high));
        p.drawText(QRectF(0, area.bottom() - 16, area.left() - 6, 16),
                   Qt::AlignRight, QString::number(low));
        p.drawText(QRectF(area.left(), area.bottom() + 4, area.width(), 18),
                   Qt::AlignLeft, QDateTime::fromMSecsSinceEpoch(from).time().toString(QStringLiteral("HH:mm:ss")));
        p.drawText(QRectF(area.left(), area.bottom() + 4, area.width(), 18),
                   Qt::AlignRight, QDateTime::fromMSecsSinceEpoch(to).time().toString(QStringLiteral("HH:mm:ss")));
        p.setPen(palette().mid().color());
        p.drawRect(area);
        p.setClipRect(area.adjusted(-2, -2, 2, 2));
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
    std::deque<DetectorTelemetry::TrendSample> m_samples;
    int m_index = 0;
    DetectorTelemetry::Field m_field = DetectorTelemetry::Field::Temperature;
    QString m_fieldLabel;
};
#endif

namespace {
class HistoryPlot final : public QWidget {
public:
    explicit HistoryPlot(QWidget *parent) : QWidget(parent)
    {
        setMinimumHeight(175);
    }

    void redraw(History::PlotSeries series, const QString &fieldLabel, const QString &detectorLabel, bool utc)
    {
        m_series = std::move(series);
        m_utc = utc;
        const QString timeKind = utc ? QObject::tr("本地时间") : QObject::tr("MCU 时间（无时区）");
        m_caption = detectorLabel.isEmpty()
            ? QObject::tr("%1 · %2").arg(fieldLabel, timeKind)
            : QObject::tr("%1 · %2 · %3").arg(detectorLabel, fieldLabel, timeKind);
        setAccessibleName(m_caption);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), palette().base());
        p.setPen(palette().text().color());
        if (m_series.isEmpty()) {
            p.drawText(rect(), Qt::AlignCenter, QObject::tr("暂无所选指标的记录"));
            return;
        }
        const QRectF area = rect().adjusted(66, 22, -14, -32);
        if (area.width() < 2 || area.height() < 2)
            return;

        qint64 begin = m_series.first().first().atMs;
        qint64 end = begin;
        double low = m_series.first().first().value;
        double high = low;
        for (const auto &segment : m_series) {
            for (const auto &point : segment) {
                begin = std::min(begin, point.atMs);
                end = std::max(end, point.atMs);
                low = std::min(low, point.value);
                high = std::max(high, point.value);
            }
        }
        if (begin == end) {
            begin -= 500;
            end += 500;
        }
        if (low == high) {
            low -= 1;
            high += 1;
        }

        const auto xy = [&](const History::PlotPoint &point) {
            return QPointF(area.left() + area.width() * double(point.atMs - begin) / double(end - begin),
                           area.bottom() - area.height() * (point.value - low) / (high - low));
        };
        const auto timeLabel = [this](qint64 epoch) {
            // MCU timestamps are encoded using UTC only to preserve the raw
            // wall-clock digits; local history displays host local time.
            const auto dt = m_utc
                ? QDateTime::fromMSecsSinceEpoch(epoch, QTimeZone::utc()).toLocalTime()
                : QDateTime::fromMSecsSinceEpoch(epoch, QTimeZone::utc());
            return dt.toString(QStringLiteral("MM-dd HH:mm:ss"));
        };
        p.drawText(QPointF(area.left(), 16), m_caption);
        p.drawText(QRectF(0, area.top(), 60, 17), Qt::AlignRight, QString::number(high, 'g', 6));
        p.drawText(QRectF(0, area.bottom() - 17, 60, 17), Qt::AlignRight, QString::number(low, 'g', 6));
        p.drawText(QRectF(area.left(), area.bottom() + 4, area.width(), 20), Qt::AlignLeft, timeLabel(begin));
        p.drawText(QRectF(area.left(), area.bottom() + 4, area.width(), 20), Qt::AlignRight, timeLabel(end));
        p.setPen(palette().mid().color());
        p.drawRect(area);
        p.setClipRect(area.adjusted(-2, -2, 2, 2));
        p.setPen(QPen(palette().highlight().color(), 2));
        for (const auto &segment : m_series) {
            if (segment.size() == 1) {
                p.drawEllipse(xy(segment.first()), 2.0, 2.0);
                continue;
            }
            QPainterPath lines(xy(segment.first()));
            for (qsizetype i = 1; i < segment.size(); ++i)
                lines.lineTo(xy(segment.at(i)));
            p.drawPath(lines);
        }
    }

private:
    History::PlotSeries m_series;
    QString m_caption;
    bool m_utc = true;
};

QComboBox *addPlot(QWidget *page, QVBoxLayout *layout, HistoryLocalTable *local, HistoryMcuTable *mcu)
{
    auto controls = new QHBoxLayout;
    auto detector = new QComboBox(page);
    auto field = new QComboBox(page);
    detector->setAccessibleName(QObject::tr("曲线探测器"));
    field->setAccessibleName(QObject::tr("曲线指标"));
    auto plot = new HistoryPlot(page);
    detector->setObjectName(local ? QStringLiteral("historyLocalDetector") : QStringLiteral("historyMcuDetector"));
    field->setObjectName(local ? QStringLiteral("historyLocalField") : QStringLiteral("historyMcuField"));
    plot->setObjectName(local ? QStringLiteral("historyLocalPlot") : QStringLiteral("historyMcuPlot"));
    for (int slot = 1; slot <= History::DetectorCount; ++slot)
        detector->addItem(QObject::tr("探测器 %1").arg(slot), slot);
    auto add = [&](const QString &label, History::PlotField value) { field->addItem(label, int(value)); };
    add(local ? QObject::tr("温度 (℃)") : QObject::tr("温度原值"), History::PlotField::Temperature);
    add(local ? QObject::tr("烟雾 (mg/m³)") : QObject::tr("烟雾原值"), History::PlotField::Smoke);
    if (local)
        add(QObject::tr("CO (ppm)"), History::PlotField::Co);
    else
        add(QObject::tr("BMS 温度原值"), History::PlotField::BmsTemperature);
    controls->addWidget(new QLabel(QObject::tr("探测器"), page));
    controls->addWidget(detector);
    controls->addWidget(new QLabel(QObject::tr("指标"), page));
    controls->addWidget(field);
    controls->addStretch();
    layout->addLayout(controls);
    layout->addWidget(plot);
    const auto redraw = [=] {
        const auto selected = static_cast<History::PlotField>(field->currentData().toInt());
        const bool isBms = selected == History::PlotField::BmsTemperature;
        detector->setEnabled(!isBms);
        auto points = local ? History::plotLocal(local->rows, detector->currentData().toInt(), selected)
                            : History::plotMcu(mcu->rows, detector->currentData().toInt(), selected);
        plot->redraw(std::move(points), field->currentText(), isBms ? QString() : detector->currentText(), local != nullptr);
    };
    QObject::connect(detector, QOverload<int>::of(&QComboBox::currentIndexChanged), plot, redraw);
    // Saving unit labels changes the selected text even while the stream is idle.
    QObject::connect(field, &QComboBox::currentTextChanged, plot, redraw);
    const QAbstractItemModel *model = local ? static_cast<QAbstractItemModel *>(local) : mcu;
    QObject::connect(model, &QAbstractItemModel::modelReset, plot, redraw);
    redraw();
    return field;
}

QTableView *tableFor(QWidget *page, QAbstractItemModel *model)
{
    auto table = new QTableView(page);
    table->setModel(model);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setDefaultSectionSize(130);
    table->verticalHeader()->setDefaultSectionSize(qMax(36, table->fontMetrics().height()+12));
    table->horizontalHeader()->resizeSection(0, 180);
    return table;
}

QString pickCsv(QWidget *parent, const QString &caption, const QString &name)
{
    QString file = QFileDialog::getSaveFileName(parent, caption, name, QObject::tr("CSV (*.csv)"));
    if (!file.isEmpty() && !file.endsWith(QStringLiteral(".csv"), Qt::CaseInsensitive)) {
        const QString withSuffix = file + QStringLiteral(".csv");
        if (QFileInfo::exists(withSuffix) && !UiDialogs::confirm(
                parent, caption, QObject::tr("%1 已存在。要覆盖这个 CSV 文件吗？").arg(withSuffix),
                QObject::tr("覆盖"), QObject::tr("取消"), QMessageBox::Question))
            return {};
        file = withSuffix;
    }
    return file;
}
}

HistoryWidget::HistoryWidget(QWidget *parent, const QString &databasePath)
    : QWidget(parent),
      m_localTable(new HistoryLocalTable(this)),
      m_mcuTable(new HistoryMcuTable(this)),
      m_localHint(new QLabel(this)),
      m_recordingStatus(new QLabel(this)),
      m_mcuHint(new QLabel(this)),
      m_refreshTimer(new QTimer(this)),
      m_cleanupTimer(new QTimer(this)),
      m_clearButton(new QPushButton(tr("清空历史"), this)),
      m_cleanupHint(new QLabel(this))
{
    auto tabs = new QTabWidget(this);
    auto outer = new QVBoxLayout(this);
    outer->setContentsMargins(24,20,24,24);
    outer->addWidget(FluentUI::title(tr("数据曲线"),"page",this));
    m_recordingStatus->setObjectName(QStringLiteral("historyRecordingStatus"));
    m_recordingStatus->setTextFormat(Qt::PlainText);
    m_recordingStatus->setWordWrap(true);
    m_recordingStatus->hide();
    outer->addWidget(m_recordingStatus);
    outer->addWidget(tabs);

    auto live = new QWidget(tabs);
    live->setObjectName(QStringLiteral("historyLiveTab"));
    auto liveLayout = new QVBoxLayout(live);
    auto liveControls = new QHBoxLayout;
    m_liveDetector = new QComboBox(live);
    m_liveDetector->setObjectName(QStringLiteral("modbusTrendDetector"));
    m_liveDetector->setAccessibleName(tr("曲线探测器"));
    for (int i = 0; i < History::DetectorCount; ++i)
        m_liveDetector->addItem(tr("探测器 %1").arg(i + 1), i);
    m_liveField = new QComboBox(live);
    m_liveField->setObjectName(QStringLiteral("modbusTrendField"));
    m_liveField->setAccessibleName(tr("曲线指标"));
#if __has_include("detectortelemetry.h")
    m_liveField->addItem(tr("温度（℃）"), int(DetectorTelemetry::Field::Temperature));
    m_liveField->addItem(tr("烟雾（mg/m³）"), int(DetectorTelemetry::Field::Smoke));
    m_liveField->addItem(tr("CO（ppm）"), int(DetectorTelemetry::Field::Co));
    m_liveField->addItem(tr("自报故障位码"), int(DetectorTelemetry::Field::Fault));
#endif
    auto *liveDetectorLabel = new QLabel(tr("探测器"), live);
    liveDetectorLabel->setBuddy(m_liveDetector);
    auto *liveFieldLabel = new QLabel(tr("指标"), live);
    liveFieldLabel->setBuddy(m_liveField);
    auto *axisNote = FluentUI::title(tr("横轴：PC 接收时刻"), "bodyQuiet", live);
    liveControls->addWidget(liveDetectorLabel);
    liveControls->addWidget(m_liveDetector);
    liveControls->addWidget(liveFieldLabel);
    liveControls->addWidget(m_liveField);
    liveControls->addStretch();
    liveControls->addWidget(axisNote);
    liveLayout->addLayout(liveControls);
#if __has_include("detectortelemetry.h")
    m_livePlot = new LiveTrendPlot(live);
    liveLayout->addWidget(m_livePlot, 1);
    connect(m_liveDetector, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this] { updateLiveTrendSelection(); });
    connect(m_liveField, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this] { updateLiveTrendSelection(); });
#else
    auto *placeholder = new QLabel(tr("暂无所选字段的有效数据"), live);
    placeholder->setAlignment(Qt::AlignCenter);
    liveLayout->addWidget(placeholder, 1);
#endif
    tabs->addTab(live, tr("实时曲线"));

    auto local = new QWidget(tabs);
    local->setObjectName(QStringLiteral("historyLocalTab"));
    auto localLayout = new QVBoxLayout(local);
    auto exportLocalButton = new QPushButton(tr("导出 CSV…"), local);
    exportLocalButton->setObjectName(QStringLiteral("exportLocalHistory"));
    auto refreshButton = new QPushButton(tr("刷新"), local);
    refreshButton->setObjectName(QStringLiteral("refreshLocalHistory"));
    auto localActions = new QHBoxLayout;
    localActions->addWidget(refreshButton);
    localActions->addWidget(exportLocalButton);
    localActions->addStretch();
    m_clearButton->setObjectName(QStringLiteral("clearLocalHistory"));
    m_clearButton->setAutoDefault(false);
    localActions->addWidget(m_clearButton);
    localLayout->addWidget(m_localHint);
    localLayout->addLayout(localActions);
    m_cleanupHint->setObjectName(QStringLiteral("localCleanupStatus"));
    m_cleanupHint->setWordWrap(true);
    m_cleanupHint->setTextFormat(Qt::PlainText);
    m_cleanupHint->hide();
    localLayout->addWidget(m_cleanupHint);
    m_localField = addPlot(local, localLayout, m_localTable, nullptr);
    m_localView = tableFor(local, m_localTable);
    auto *localHeader = m_localView->horizontalHeader();
    localHeader->setMinimumSectionSize(56);
    for (int col = 0; col < 6; ++col)
        localHeader->setSectionResizeMode(col, QHeaderView::ResizeToContents);
    localHeader->setSectionResizeMode(6, QHeaderView::Stretch);
    localHeader->setStretchLastSection(true);
    localLayout->addWidget(m_localView);
    tabs->addTab(local, tr("本机历史"));

    auto mcu = new QWidget(tabs);
    mcu->setObjectName(QStringLiteral("historyMcuTab"));
    auto mcuLayout = new QVBoxLayout(mcu);
    auto openButton = new QPushButton(tr("导入日志…"), mcu);
    openButton->setObjectName(QStringLiteral("importMcuLogs"));
    auto exportMcuButton = new QPushButton(tr("导出 CSV…"), mcu);
    exportMcuButton->setObjectName(QStringLiteral("exportMcuLogs"));
    exportMcuButton->setEnabled(false);
    auto mcuActions = new QHBoxLayout;
    mcuActions->addWidget(openButton);
    mcuActions->addWidget(exportMcuButton);
    mcuActions->addStretch();
    mcuLayout->addWidget(m_mcuHint);
    mcuLayout->addLayout(mcuActions);
    addPlot(mcu, mcuLayout, nullptr, m_mcuTable);
    mcuLayout->addWidget(tableFor(mcu, m_mcuTable));
    tabs->addTab(mcu, tr("MCU 日志"));

    for (auto *hint : {m_localHint, m_mcuHint}) {
        hint->setWordWrap(true);
        hint->setTextFormat(Qt::PlainText);
    }
    m_mcuHint->setText(tr("导入 MCU 日志（data.log / data_0…94.log）查看各探测器曲线与原值。"));
    setReadoutUnits(DetectorReadoutStyle::saved());
    const auto path = databasePath.isEmpty()
        ? History::localHistoryPath(QCoreApplication::applicationDirPath()) : databasePath;
    m_localHint->setToolTip(QDir::toNativeSeparators(path));
    if (!path.isEmpty())
        m_localStore = std::make_unique<History::LocalStore>(path);
    if (m_localStore && m_localStore->isOpen()) {
        m_writerThread = new QThread(this);
        m_writer = new HistoryWriterWorker(path);
        m_writer->moveToThread(m_writerThread);
        connect(m_writerThread, &QThread::finished, m_writer, &QObject::deleteLater);
        connect(m_writer, &HistoryWriterWorker::batchWritten, this, &HistoryWidget::onBatchWritten, Qt::QueuedConnection);
        m_writerThread->start();
    }
    exportLocalButton->setEnabled(m_localStore && m_localStore->isOpen());
    m_clearButton->setEnabled(exportLocalButton->isEnabled());
    m_cleanupTimer->setObjectName(QStringLiteral("localCleanupTimer"));
    m_cleanupTimer->setSingleShot(true);
    connect(m_clearButton, &QPushButton::clicked, this, &HistoryWidget::confirmClear);
    connect(m_cleanupTimer, &QTimer::timeout, this, &HistoryWidget::cleanupStep);
    if (m_clearButton->isEnabled())
        m_cleanupTimer->start(1000);

    connect(refreshButton, &QPushButton::clicked, this, &HistoryWidget::refreshLocal);
    connect(exportLocalButton, &QPushButton::clicked, this, &HistoryWidget::exportLocal);
    connect(openButton, &QPushButton::clicked, this, &HistoryWidget::importMcuFiles);
    connect(exportMcuButton, &QPushButton::clicked, this, &HistoryWidget::exportMcu);
    connect(m_mcuTable, &QAbstractItemModel::modelReset, this, [=] {
        exportMcuButton->setEnabled(!m_mcuTable->rows.isEmpty());
    });
    m_refreshTimer->setInterval(1000);
    m_refreshTimer->setSingleShot(true);
    connect(m_refreshTimer, &QTimer::timeout, this, &HistoryWidget::refreshLocal);
    refreshLocal();
}

HistoryWidget::~HistoryWidget()
{
    if (!m_writer || !m_writerThread)
        return;
    if (m_maintenancePaused) {
        m_writer->resume();
        m_maintenancePaused = false;
    }
    if (!m_writer->waitIdle(5000))
        qWarning() << "[History] Writer did not drain before widget destruction";
    m_writer->requestStop();
    m_writerThread->quit();
    if (!m_writerThread->wait(5000)) {
        qWarning() << "[History] Writer thread did not stop within timeout; detaching for safe teardown";
        // Never destroy a running QThread as a child of this widget. Let it
        // finish on its own and dispose of itself once it eventually exits.
        m_writerThread->setParent(nullptr);
        connect(m_writerThread, &QThread::finished, m_writerThread, &QObject::deleteLater);
    }
}

bool HistoryWidget::flushPendingWrites(int timeoutMs)
{
    if (!m_writer)
        return true;
    QElapsedTimer elapsed;
    elapsed.start();
    for (;;) {
        const qint64 remaining = qMax<qint64>(0, timeoutMs - elapsed.elapsed());
        const bool idle = m_writer->waitIdle(static_cast<int>(remaining));
        // Deliver queued batchWritten notifications before checking again: a
        // committed data batch may enqueue a deferred gap marker that still
        // needs to be written. Excluding user input avoids re-entrant clicks.
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        if (idle && m_writer->waitIdle(0))
            return true;
        if (elapsed.elapsed() >= timeoutMs)
            return false;
    }
}

bool HistoryWidget::pauseWriterForMaintenance(int timeoutMs)
{
    if (!m_writer)
        return true;
    if (m_maintenancePaused)
        return true;
    if (!m_writer->pause(timeoutMs))
        return false;
    m_maintenancePaused = true;
    return true;
}

void HistoryWidget::resumeWriterAfterMaintenance()
{
    if (!m_writer || !m_maintenancePaused)
        return;
    m_maintenancePaused = false;
    m_writer->resume();
}

void HistoryWidget::setRecordingStatus(const QString &message, bool recovered)
{
    const auto tone = recovered ? QStringLiteral("warning") : QStringLiteral("danger");
    if (m_recordingStatus->text() == message
        && (message.isEmpty() || m_recordingStatus->property("tone").toString() == tone))
        return;
    m_recordingStatus->setText(message);
    m_recordingStatus->setProperty("tone", tone);
    m_recordingStatus->style()->unpolish(m_recordingStatus);
    m_recordingStatus->style()->polish(m_recordingStatus);
    m_recordingStatus->setVisible(!message.isEmpty());
}

bool HistoryWidget::enqueueBatch(QVector<History::LocalSample> batch)
{
    if (!m_localStore || !m_localStore->isOpen() || !m_writer || batch.isEmpty())
        return false;
    bool hasData = false;
    for (const auto &sample : batch) {
        if (!History::isValidLocalSample(sample)) {
            m_appendError = true;
            setRecordingStatus(tr("采样记录无效，本次数据未写入本机历史。"));
            m_localHint->setText(tr("本机记录未保存：%1。采样记录无效。")
                                 .arg(QDir::toNativeSeparators(m_localStore->filePath())));
            return false;
        }
        if (!sample.streamGap)
            hasData = true;
    }
    m_writer->enqueue(std::move(batch));
    if (hasData)
        ++m_pendingDataBatches;
    return true;
}

void HistoryWidget::onBatchWritten(bool ok, int dataBatches, int gapBatches, bool lastEventWasGap,
                                   const QString &error, quint64 lostRows)
{
    m_pendingDataBatches = qMax(0, m_pendingDataBatches - qMax(0, dataBatches));
    m_pendingGapEvents = qMax(0, m_pendingGapEvents - qMax(0, gapBatches));
    if (!ok) {
        m_appendError = true;
        setRecordingStatus(tr("本机历史写入失败，已累计丢失 %1 行。请查看「本机历史」。").arg(lostRows));
        m_localHint->setText(tr("本机记录未保存：%1。请检查写入权限和剩余空间。%2 已累计丢失 %3 行。")
                             .arg(QDir::toNativeSeparators(m_localStore->filePath()), error)
                             .arg(lostRows));
    } else {
        // A successful write cannot recover rows lost earlier in this session.
        m_appendError = lostRows > 0;
        if (m_appendError) {
            setRecordingStatus(tr("本机历史已恢复写入，已累计丢失 %1 行。").arg(lostRows), true);
            m_localHint->setText(tr("后续记录仍在继续保存，已丢失的记录无法补回。"));
        }
        if (dataBatches > 0 || gapBatches > 0)
            m_detectorStreamRecorded = !lastEventWasGap;
    }
    if (m_deferredDetectorGap && m_pendingDataBatches == 0) {
        const QDateTime gapAt = m_deferredGapAt;
        m_deferredDetectorGap = false;
        m_deferredGapAt = {};
        if (m_detectorStreamRecorded && gapAt.isValid() && m_pendingGapEvents == 0) {
            History::LocalSample event;
            event.observedAt = gapAt;
            event.streamGap = true;
            event.statusText = tr("采样流中断（本机标记）");
            if (enqueueBatch({std::move(event)}))
                ++m_pendingGapEvents;
        }
    }
    if (!m_refreshTimer->isActive())
        m_refreshTimer->start();
}

bool HistoryWidget::appendLocalSample(const History::LocalSample &sample)
{
    return enqueueBatch({sample});
}

void HistoryWidget::setReadoutUnits(const DetectorReadoutStyle::Units &units)
{
    namespace Style = DetectorReadoutStyle;
    const std::array<QString, Style::Count> names{tr("温度"), tr("烟雾"), tr("CO")};
    if (m_liveField) {
#if __has_include("detectortelemetry.h")
        static const std::array<DetectorTelemetry::Field, Style::Count> liveFields{
            DetectorTelemetry::Field::Temperature,
            DetectorTelemetry::Field::Smoke,
            DetectorTelemetry::Field::Co
        };
        for (int i = 0; i < Style::Count; ++i) {
            const auto metric = static_cast<Style::Metric>(i);
            const int idx = m_liveField->findData(int(liveFields[static_cast<size_t>(i)]));
            if (idx >= 0)
                m_liveField->setItemText(idx, tr("%1（%2）").arg(names[static_cast<size_t>(i)],
                                                                 Style::label(metric, units[static_cast<size_t>(i)])));
        }
#endif
    }
    if (m_localField) {
        static const std::array<History::PlotField, Style::Count> localFields{
            History::PlotField::Temperature,
            History::PlotField::Smoke,
            History::PlotField::Co
        };
        for (int i = 0; i < Style::Count; ++i) {
            const auto metric = static_cast<Style::Metric>(i);
            const int idx = m_localField->findData(int(localFields[static_cast<size_t>(i)]));
            if (idx >= 0)
                m_localField->setItemText(idx, tr("%1 (%2)").arg(names[static_cast<size_t>(i)],
                                                                 Style::label(metric, units[static_cast<size_t>(i)])));
        }
    }
    updateLiveTrendSelection();
}

void HistoryWidget::updateLiveTrendSelection()
{
#if __has_include("detectortelemetry.h")
    if (!m_livePlot || !m_liveDetector || !m_liveField)
        return;
    m_livePlot->select(m_liveDetector->currentData().toInt(),
                       static_cast<DetectorTelemetry::Field>(m_liveField->currentData().toInt()),
                       m_liveField->currentText());
#endif
}

#if __has_include("detectortelemetry.h")
void HistoryWidget::recordDetectorSnapshot(const DetectorTelemetry::Snapshot &snapshot)
{
    using DetectorTelemetry::Field;
    static_assert(DetectorTelemetry::MaxDetectors == History::DetectorCount);
    if (!snapshot.receivedUtc.isValid() || snapshot.detectorCount < 1 ||
        snapshot.detectorCount > DetectorTelemetry::MaxDetectors)
        return;
    if (m_livePlot)
        m_livePlot->add({snapshot.receivedUtc, snapshot});
    QVector<History::LocalSample> batch;
    batch.reserve(snapshot.detectorCount);
    for (int i = 0; i < snapshot.detectorCount; ++i) {
        const auto &reading = snapshot.detectors[static_cast<size_t>(i)];
        const auto code = reading.value(Field::Fault);
        if (!code)
            continue;
        History::LocalSample row;
        row.observedAt = snapshot.receivedUtc;
        row.detector = i + 1;
        row.temperature = reading.value(Field::Temperature);
        row.smoke = reading.value(Field::Smoke);
        row.co = reading.value(Field::Co);
        row.statusCode = quint16(*code);
        row.statusText = *code == 0 ? tr("无自报故障") : tr("探测器自报故障（保留原码）");
        if (History::isValidLocalSample(row))
            batch.push_back(std::move(row));
    }
    if (batch.isEmpty()) {
        recordDetectorGap(snapshot.receivedUtc);
        return;
    }
    enqueueBatch(std::move(batch));
}

void HistoryWidget::recordDetectorGap(const QDateTime &atUtc)
{
    if (!atUtc.isValid())
        return;
    if (m_livePlot)
        m_livePlot->add({atUtc, std::nullopt});
    // Keep the first interruption time and avoid queueing a second marker for
    // the same pending stream transition.
    if (m_pendingGapEvents > 0 || m_deferredDetectorGap)
        return;
    if (m_pendingDataBatches > 0) {
        m_deferredDetectorGap = true;
        m_deferredGapAt = atUtc;
        return;
    }
    if (!m_detectorStreamRecorded)
        return;
    History::LocalSample event;
    event.observedAt = atUtc;
    event.streamGap = true;
    event.statusText = tr("采样流中断（本机标记）");
    if (enqueueBatch({std::move(event)}))
        ++m_pendingGapEvents;
}
#endif

bool HistoryWidget::refreshLocal()
{
    if (!m_localStore) {
        setRecordingStatus(tr("本机历史不可用，当前数据不会保存。"));
        m_localHint->setText(tr("无法确定本机历史的数据目录。"));
        return false;
    }
    if (!m_localStore->isOpen()) {
        setRecordingStatus(tr("本机历史不可用，当前数据不会保存。请查看「本机历史」。"));
        m_localHint->setText(tr("本机历史不可用：%1。请检查目录和文件的写入权限。"
                                "设备监测仍可使用。%2")
                             .arg(QDir::toNativeSeparators(m_localStore->filePath()),
                                  m_localStore->openError()));
        return false;
    }
    QString error;
    auto data = m_localStore->recent(error);
    if (!error.isEmpty()) {
        if (!m_appendError) {
            setRecordingStatus(tr("无法读取本机历史，将自动重试。"));
            m_localHint->setText(tr("无法读取本机历史，将自动重试：%1").arg(error));
        }
        // Retry only the bounded read, not a committed clear or cleanup.
        m_refreshTimer->start();
        return false;
    }
    m_refreshTimer->stop();
    if (data.isEmpty())
        m_detectorStreamRecorded = false;
    // New samples prepend rows. Keep the records, not the old row numbers,
    // selected after replacement; the bounded list can evict old records.
    auto *selection = m_localView->selectionModel();
    const auto rowId = [this](int row) -> qint64 {
        const auto &rows = m_localTable->rows;
        return row >= 0 && row < rows.size() ? rows.at(row).rowId : 0;
    };
    QSet<qint64> selected;
    for (const auto &index : selection->selectedRows()) {
        if (const auto id = rowId(index.row()); id != 0) selected.insert(id);
    }
    const auto current = selection->currentIndex();
    const auto currentId = rowId(current.row());
    const int currentColumn = current.column();
    const auto topId = m_localView->verticalScrollBar()->value() != 0
        ? rowId(m_localView->rowAt(0)) : 0;
    m_localTable->replace(std::move(data));

    if (!selected.isEmpty() || currentId || topId) {
        QItemSelection restored;
        QModelIndex currentIndex, topIndex;
        const int lastColumn = m_localTable->columnCount({}) - 1;
        for (int row = 0; row < m_localTable->rows.size(); ++row) {
            const auto id = rowId(row);
            if (selected.contains(id))
                restored.select(m_localTable->index(row, 0), m_localTable->index(row, lastColumn));
            if (currentId && id == currentId)
                currentIndex = m_localTable->index(row, currentColumn);
            if (topId && id == topId)
                topIndex = m_localTable->index(row, 0);
        }
        if (!restored.isEmpty()) selection->select(restored, QItemSelectionModel::Select);
        if (currentIndex.isValid()) selection->setCurrentIndex(currentIndex, QItemSelectionModel::NoUpdate);
        if (topIndex.isValid()) m_localView->scrollTo(topIndex, QAbstractItemView::PositionAtTop);
    }
    if (!m_appendError) {
        setRecordingStatus({});
        m_localHint->setText(m_localTable->rows.isEmpty()
            ? tr("暂无记录 · 自动保留 %1 天，最多显示 %2 行，导出含全部")
                  .arg(History::RetentionDays).arg(History::LatestLocalRows)
            : tr("显示最近 %1 行（上限 %2 行 · 自动保留 %3 天 · 导出含全部）")
                  .arg(m_localTable->rows.size()).arg(History::LatestLocalRows).arg(History::RetentionDays));
    }
    return true;
}

void HistoryWidget::confirmClear()
{
    if (m_clear || !m_localStore || !m_localStore->isOpen())
        return;
    // Stop automatic work while the modal confirmation runs a nested event loop.
    const int remaining = m_cleanupTimer->remainingTime();
    m_cleanupTimer->stop();
    QMessageBox box(QMessageBox::Warning, tr("清空本机历史？"),
                    tr("分批删除清理开始前的全部记录（不限当前表格），删除后无法恢复。\n"
                       "不影响清理开始后新增的记录、MCU 日志和已导出的 CSV。"),
                    QMessageBox::Cancel, this);
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(tr("数据库：%1\n共用此库的用户也受影响；其他窗口写入时停止清理，已删批次不撤销。")
                           .arg(QDir::toNativeSeparators(m_localStore->filePath())));
    auto confirm = box.addButton(tr("清空本机历史"), QMessageBox::DestructiveRole);
    if (auto *cancelBtn = box.button(QMessageBox::Cancel))
        cancelBtn->setText(tr("取消"));
    box.setDefaultButton(QMessageBox::Cancel);
    box.setEscapeButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != confirm) {
        m_cleanupTimer->start(qMax(0, remaining));
        return;
    }
    if (!flushPendingWrites(5000)) {
        m_cleanupHint->setText(tr("本机历史尚未保存完成，暂时无法开始清空，请稍后重试。"));
        m_cleanupHint->show();
        m_cleanupTimer->start(qMax(0, remaining));
        return;
    }
    if (!pauseWriterForMaintenance(5000)) {
        m_cleanupHint->setText(tr("本机历史正在写入，暂时无法开始清空，请稍后重试。"));
        m_cleanupHint->show();
        m_cleanupTimer->start(qMax(0, remaining));
        return;
    }
    m_clearButton->setEnabled(false);
    m_cleanupTimer->setTimerType(Qt::PreciseTimer);
    m_clear.emplace();
    m_reclaiming = false;
    m_sweepTime = {};
    m_removedOldRows = false;
    cleanupStep(); // Define the deletion set in the first transaction.
}

void HistoryWidget::cleanupStep()
{
    constexpr int hourly = 60 * 60 * 1000;
    constexpr int nextBatch = 100;
    QString error;
    const auto status = [this](const QString &text, bool maintenanceWarning = false) {
        m_maintenanceWarning = maintenanceWarning;
        m_cleanupHint->setText(text);
        m_cleanupHint->show();
    };
    if (!m_maintenancePaused && !pauseWriterForMaintenance(5000)) {
        status(tr("本机历史维护稍后重试：数据库正在写入。"), true);
        m_cleanupTimer->start(nextBatch);
        return;
    }
    if (m_reclaiming) {
        bool more = false;
        if (!m_localStore->releasePages(more, error))
            status(tr("记录清理已结束，磁盘空间暂未整理：%1").arg(error), true);
        m_reclaiming = more;
        resumeWriterAfterMaintenance();
        m_cleanupTimer->start(more ? nextBatch : hourly);
        return;
    }
    if (m_clear) {
        const bool ok = m_localStore->clearBatch(*m_clear, error);
        const auto count = m_clear->removed;
        if (ok && m_clear->more) {
            // Manual clears can span millions of rows. Yield between
            // bounded commits, without applying the slower automatic cadence.
            if (count == History::ManualCleanupRows || count % (16 * History::ManualCleanupRows) == 0)
                status(tr("正在清空本机历史，已删除 %1 行。").arg(count));
            m_cleanupTimer->start(1);
            return;
        }
        m_clear.reset();
        m_cleanupTimer->setTimerType(Qt::CoarseTimer);
        m_clearButton->setEnabled(true);
        resumeWriterAfterMaintenance();
        if (ok || count > 0) {
            // On partial completion do not leave deleted rows painted.
            m_localTable->replace({});
            refreshLocal();
        }
        status(ok ? tr("已清空清理开始时的本机历史，共删除 %1 行。").arg(count)
                  : tr("本机历史未清空，已删除 %1 行：%2").arg(count).arg(error));
        m_reclaiming = ok;
    } else {
        if (!m_sweepTime.isValid())
            m_sweepTime = QDateTime::currentDateTimeUtc();
        int removed = 0;
        const bool ok = m_localStore->pruneBatch(m_sweepTime, removed, error);
        m_removedOldRows |= removed > 0;
        if (ok && removed == History::CleanupRows) {
            resumeWriterAfterMaintenance();
            m_cleanupTimer->start(nextBatch);
            return;
        }
        // Another instance can remove rows even when our DELETE affected none.
        if ((ok || m_removedOldRows) && !refreshLocal())
            m_localTable->replace({});
        if (!ok)
            status(tr("本机历史自动清理未完成：%1").arg(error), true);
        else if (m_maintenanceWarning) {
            m_cleanupHint->hide();
            m_cleanupHint->clear();
            m_maintenanceWarning = false;
        }
        m_sweepTime = {};
        m_removedOldRows = false;
        m_reclaiming = ok;
        resumeWriterAfterMaintenance();
    }
    m_cleanupTimer->start(m_reclaiming ? nextBatch : hourly);
}

void HistoryWidget::importMcuFiles()
{
    const auto paths = QFileDialog::getOpenFileNames(this, tr("选择本机上的 MCU 数据日志"), {},
        tr("MCU 数据日志 (data.log data_*.log)"));
    if (paths.isEmpty())
        return;
    // A deliberate new selection replaces the old view, including when the
    // new selection has no usable rows. Cancel leaves the current view alone.
    m_mcuTable->replace({});
    auto imported = History::importMcuLogs(paths);
    if (!imported.fatalError.isEmpty()) {
        m_mcuHint->setText(tr("已清除上次结果。本次导入未应用：%1").arg(imported.fatalError));
        return;
    }
    const auto summary = tr("已导入 %1 行（跳过 %2 行）")
        .arg(imported.records.size()).arg(imported.rejectedLines);
    const auto skipped = imported.fileErrors.isEmpty()
        ? QString() : tr(" · 未读入：%1").arg(imported.fileErrors.join(QStringLiteral("，")));
    if (imported.records.isEmpty()) {
        m_mcuHint->setText(tr("已清除上次结果。未找到有效记录（跳过 %1 行）").arg(imported.rejectedLines) + skipped);
        return;
    }
    m_mcuTable->replace(std::move(imported.records));
    m_mcuHint->setText(summary + skipped);
}

void HistoryWidget::exportLocal()
{
    if (!m_localStore) {
        UiDialogs::warning(this, tr("导出失败"), tr("本机历史不可用。"));
        return;
    }
    if (m_clear) {
        UiDialogs::warning(this, tr("导出失败"), tr("正在清空本机历史，请等待清理完成后再导出。"));
        return;
    }
    const QString filename = pickCsv(this, tr("导出本机历史"), QStringLiteral("local-history.csv"));
    if (filename.isEmpty())
        return;
    if (!flushPendingWrites(5000)) {
        UiDialogs::warning(this, tr("导出失败"), tr("尚未等待本机历史保存完成，请稍后重试。"));
        return;
    }
    if (!pauseWriterForMaintenance(5000)) {
        UiDialogs::warning(this, tr("导出失败"), tr("本机历史正在写入，请稍后重试。"));
        return;
    }
    QString error;
    const bool ok = m_localStore->exportCsv(filename, error);
    resumeWriterAfterMaintenance();
    if (!ok)
        UiDialogs::warning(this, tr("导出失败"), error);
}

void HistoryWidget::exportMcu()
{
    if (m_mcuTable->rows.isEmpty())
        return;
    const QString filename = pickCsv(this, tr("导出 MCU 日志"), QStringLiteral("mcu-history.csv"));
    if (filename.isEmpty())
        return;
    QString error;
    if (!History::exportMcuCsv(filename, m_mcuTable->rows, error))
        UiDialogs::warning(this, tr("导出失败"), error);
}

#include "historywidget.moc"
