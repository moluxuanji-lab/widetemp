#include "fluentui.h"
#include "historywidget.h"

#if __has_include("detectortelemetry.h")
#include "detectortelemetry.h"
#endif

#include <QAbstractTableModel>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QItemSelectionModel>
#include <QScrollBar>
#include <QSet>
#include <QPushButton>
#include <QPainter>
#include <QPainterPath>
#include <QCoreApplication>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QTimeZone>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <utility>

class HistoryLocalTable final : public QAbstractTableModel {
public:
    explicit HistoryLocalTable(QObject *p) : QAbstractTableModel(p) {}
    int rowCount(const QModelIndex &parent) const override { return parent.isValid() ? 0 : int(rows.size()); }
    int columnCount(const QModelIndex &parent) const override { return parent.isValid() ? 0 : 7; }
    QVariant data(const QModelIndex &idx, int role) const override
    {
        return idx.isValid() && role == Qt::DisplayRole
            ? QVariant(History::localFields(rows.at(idx.row())).at(idx.column())) : QVariant();
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation == Qt::Horizontal && role == Qt::DisplayRole) {
            const QStringList names{tr("时间 (UTC)"), tr("探测器"), tr("温度 (°C)"),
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

namespace {
class HistoryPlot final : public QWidget {
public:
    explicit HistoryPlot(QWidget *parent) : QWidget(parent)
    {
        setMinimumHeight(160);
    }

    void redraw(History::PlotSeries series, const QString &fieldLabel, bool utc)
    {
        m_series = std::move(series);
        m_fieldLabel = fieldLabel;
        m_utc = utc;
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
        const auto timeLabel = [](qint64 epoch) {
            // MCU timestamps are encoded using UTC only to preserve the raw
            // wall-clock digits; the MCU axis is explicitly not labelled UTC.
            return QDateTime::fromMSecsSinceEpoch(epoch, QTimeZone::utc()).toString(QStringLiteral("MM-dd HH:mm:ss"));
        };
        p.drawText(QPointF(area.left(), 16), QObject::tr("%1 · %2").arg(
            m_fieldLabel, m_utc ? QObject::tr("UTC") : QObject::tr("MCU 时间（无时区）")));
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
    QString m_fieldLabel;
    bool m_utc = true;
};

void addPlot(QWidget *page, QVBoxLayout *layout, HistoryLocalTable *local, HistoryMcuTable *mcu)
{
    auto controls = new QHBoxLayout;
    auto detector = new QComboBox(page);
    auto field = new QComboBox(page);
    auto plot = new HistoryPlot(page);
    detector->setObjectName(local ? QStringLiteral("historyLocalDetector") : QStringLiteral("historyMcuDetector"));
    field->setObjectName(local ? QStringLiteral("historyLocalField") : QStringLiteral("historyMcuField"));
    plot->setObjectName(local ? QStringLiteral("historyLocalPlot") : QStringLiteral("historyMcuPlot"));
    for (int slot = 1; slot <= History::DetectorCount; ++slot)
        detector->addItem(QObject::tr("探测器 %1").arg(slot), slot);
    auto add = [&](const QString &label, History::PlotField value) { field->addItem(label, int(value)); };
    add(local ? QObject::tr("温度 (°C)") : QObject::tr("温度原值"), History::PlotField::Temperature);
    add(local ? QObject::tr("烟雾 (mg/m³)") : QObject::tr("烟雾原值"), History::PlotField::Smoke);
    if (local)
        add(QObject::tr("CO (ppm)"), History::PlotField::Co);
    else
        add(QObject::tr("BMS 温度原值"), History::PlotField::BmsTemperature);
    controls->addWidget(new QLabel(QObject::tr("历史曲线"), page));
    controls->addWidget(detector);
    controls->addWidget(field);
    controls->addStretch();
    layout->addLayout(controls);
    layout->addWidget(plot);
    const auto redraw = [=] {
        const auto selected = static_cast<History::PlotField>(field->currentData().toInt());
        detector->setEnabled(selected != History::PlotField::BmsTemperature);
        auto points = local ? History::plotLocal(local->rows, detector->currentData().toInt(), selected)
                            : History::plotMcu(mcu->rows, detector->currentData().toInt(), selected);
        plot->redraw(std::move(points), field->currentText(), local != nullptr);
    };
    QObject::connect(detector, QOverload<int>::of(&QComboBox::currentIndexChanged), plot, redraw);
    QObject::connect(field, QOverload<int>::of(&QComboBox::currentIndexChanged), plot, redraw);
    const QAbstractItemModel *model = local ? static_cast<QAbstractItemModel *>(local) : mcu;
    QObject::connect(model, &QAbstractItemModel::modelReset, plot, redraw);
    redraw();
}

QTableView *tableFor(QWidget *page, QAbstractItemModel *model)
{
    auto table = new QTableView(page);
    table->setModel(model);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setDefaultSectionSize(130);
    table->horizontalHeader()->resizeSection(0, 180);
    return table;
}

QString pickCsv(QWidget *parent, const QString &caption, const QString &name)
{
    QString file = QFileDialog::getSaveFileName(parent, caption, name, QObject::tr("CSV (*.csv)"));
    if (!file.isEmpty() && !file.endsWith(QStringLiteral(".csv"), Qt::CaseInsensitive)) {
        const QString withSuffix = file + QStringLiteral(".csv");
        if (QFileInfo::exists(withSuffix) && QMessageBox::question(parent, caption,
            QObject::tr("%1 已存在。要覆盖这个 CSV 文件吗？").arg(withSuffix)) != QMessageBox::Yes)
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
      m_mcuHint(new QLabel(this)),
      m_refreshTimer(new QTimer(this)),
      m_cleanupTimer(new QTimer(this)),
      m_clearButton(new QPushButton(tr("清空本机历史"), this)),
      m_cleanupHint(new QLabel(this))
{
    auto tabs = new QTabWidget(this);
    auto outer = new QVBoxLayout(this);
    outer->setContentsMargins(24,20,24,24);
    outer->addWidget(FluentUI::title(tr("历史记录"),"page",this));
    outer->addWidget(tabs);

    auto local = new QWidget(tabs);
    auto localLayout = new QVBoxLayout(local);
    auto exportLocalButton = new QPushButton(tr("导出本机历史 CSV…"), local);
    auto refreshButton = new QPushButton(tr("刷新本机历史"), local);
    auto localActions = new QHBoxLayout;
    localActions->addWidget(refreshButton);
    localActions->addWidget(exportLocalButton);
    localActions->addStretch();
    m_clearButton->setObjectName(QStringLiteral("clearLocalHistory"));
    m_clearButton->setAutoDefault(false);
    localActions->addWidget(m_clearButton);
    auto policy = new QLabel(tr("本机历史保留最近 %1 天，超期记录自动分批清理。需要长期保存请提前导出 CSV。")
                             .arg(History::RetentionDays), local);
    policy->setWordWrap(true);
    localLayout->addWidget(policy);
    localLayout->addWidget(m_localHint);
    localLayout->addLayout(localActions);
    m_cleanupHint->setObjectName(QStringLiteral("localCleanupStatus"));
    m_cleanupHint->setWordWrap(true);
    m_cleanupHint->setTextFormat(Qt::PlainText);
    m_cleanupHint->hide();
    localLayout->addWidget(m_cleanupHint);
    addPlot(local, localLayout, m_localTable, nullptr);
    m_localView = tableFor(local, m_localTable);
    localLayout->addWidget(m_localView);
    tabs->addTab(local, tr("本机历史"));

    auto mcu = new QWidget(tabs);
    auto mcuLayout = new QVBoxLayout(mcu);
    auto openButton = new QPushButton(tr("导入已下载的 MCU 日志…"), mcu);
    auto exportMcuButton = new QPushButton(tr("导出当前 MCU 日志 CSV…"), mcu);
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
    m_mcuHint->setText(tr("先用文件传输功能按需下载 data.log 或 data_0.log–data_94.log，再选择本地文件。"
                          "这里只读取原值，不主动访问设备；MCU 日志未记录 CO 或状态。"));
    const auto path = databasePath.isEmpty()
        ? History::localHistoryPath(QCoreApplication::applicationDirPath()) : databasePath;
    m_localHint->setToolTip(QDir::toNativeSeparators(path));
    if (!path.isEmpty())
        m_localStore = std::make_unique<History::LocalStore>(path);
    exportLocalButton->setEnabled(m_localStore && m_localStore->isOpen());
    m_clearButton->setEnabled(exportLocalButton->isEnabled());
    m_cleanupTimer->setObjectName(QStringLiteral("localCleanupTimer"));
    m_cleanupTimer->setSingleShot(true);
    connect(m_clearButton, &QPushButton::clicked, this, &HistoryWidget::confirmClear);
    connect(m_cleanupTimer, &QTimer::timeout, this, &HistoryWidget::cleanupStep);
    if (m_clearButton->isEnabled())
        m_cleanupTimer->start(1000);
    refreshLocal();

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
}

HistoryWidget::~HistoryWidget() = default;

bool HistoryWidget::appendLocalSample(const History::LocalSample &sample)
{
    if (!m_localStore || !m_localStore->isOpen())
        return false;
    QString error;
    if (!m_localStore->append(sample, error)) {
        m_appendError = true;
        m_localHint->setText(tr("本机记录未保存：%1。请检查写入权限和剩余空间。%2")
                             .arg(QDir::toNativeSeparators(m_localStore->filePath()), error));
        return false;
    }
    m_appendError = false;
    m_gotLocalSample = m_gotLocalSample || !sample.streamGap;
    if (!m_refreshTimer->isActive())
        m_refreshTimer->start();
    return true;
}

#if __has_include("detectortelemetry.h")
void HistoryWidget::recordDetectorSnapshot(const DetectorTelemetry::Snapshot &snapshot)
{
    using DetectorTelemetry::Field;
    static_assert(DetectorTelemetry::MaxDetectors == History::DetectorCount);
    if (!snapshot.receivedUtc.isValid() || snapshot.detectorCount < 1 ||
        snapshot.detectorCount > DetectorTelemetry::MaxDetectors)
        return;
    bool savedAny = false;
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
        if (!appendLocalSample(row))
            return;
        m_detectorStreamRecorded = true;
        savedAny = true;
    }
    if (!savedAny)
        recordDetectorGap(snapshot.receivedUtc);
}

void HistoryWidget::recordDetectorGap(const QDateTime &atUtc)
{
    if (!m_detectorStreamRecorded || !atUtc.isValid())
        return;
    m_detectorStreamRecorded = false;
    History::LocalSample event;
    event.observedAt = atUtc;
    event.streamGap = true;
    event.statusText = tr("采样流中断（本机标记）");
    appendLocalSample(event);
}
#endif

bool HistoryWidget::refreshLocal()
{
    if (!m_localStore) {
        m_localHint->setText(tr("无法确定本机历史的数据目录。"));
        return false;
    }
    if (!m_localStore->isOpen()) {
        m_localHint->setText(tr("本机历史不可用：%1。请检查目录和文件的写入权限。"
                                "设备监测仍可使用。%2")
                             .arg(QDir::toNativeSeparators(m_localStore->filePath()),
                                  m_localStore->openError()));
        return false;
    }
    QString error;
    auto data = m_localStore->recent(error);
    if (!error.isEmpty()) {
        m_localHint->setText(tr("无法读取本机历史：%1").arg(error));
        return false;
    }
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
        m_localHint->setText((m_gotLocalSample
            ? tr("仅记录通过校验的卡片数据；缺测留空。")
            : tr("本次会话尚未收到有效探测器卡片样本，不记录旧 UDP 或运行时间。")) +
            tr(" 显示最近 %1 行（共显示 %2 行），CSV 导出包含全部已保存记录。")
                .arg(History::LatestLocalRows).arg(m_localTable->rows.size()));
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
                    tr("将分批删除确认时保存的全部本机记录，不仅是表格中的最近记录。"
                       "删除后无法恢复。新采集的记录、MCU 日志和已导出的 CSV 不受影响。"),
                    QMessageBox::Cancel, this);
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(tr("数据库：%1\n共用这份数据库的其他用户也会受影响。"
                              "请等待清理完成，中途退出只会删除已完成的批次。")
                           .arg(QDir::toNativeSeparators(m_localStore->filePath())));
    auto confirm = box.addButton(tr("清空本机历史"), QMessageBox::DestructiveRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.setEscapeButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != confirm) {
        m_cleanupTimer->start(qMax(0, remaining));
        return;
    }
    m_clearButton->setEnabled(false);
    m_cleanupTimer->setTimerType(Qt::PreciseTimer);
    m_clear.emplace();
    m_reclaiming = false;
    m_sweepTime = {};
    m_removedOldRows = false;
    cleanupStep(); // Snapshot before yielding to new samples.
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
    if (m_reclaiming) {
        bool more = false;
        if (!m_localStore->releasePages(more, error))
            status(tr("记录清理已结束，磁盘空间暂未整理：%1").arg(error), true);
        m_reclaiming = more;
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
        if (ok || count > 0) {
            // On partial completion do not leave deleted rows painted.
            m_localTable->replace({});
            if (!refreshLocal()) {
                status(ok ? tr("已删除 %1 行，列表暂未刷新。").arg(count)
                          : tr("本机历史未清空，已删除 %1 行，列表暂未刷新：%2").arg(count).arg(error));
                m_cleanupTimer->start(hourly);
                return;
            }
            if (ok && m_localTable->rows.isEmpty())
                m_detectorStreamRecorded = false;
        }
        status(ok ? tr("已清空确认时的本机历史，共删除 %1 行。").arg(count)
                  : tr("本机历史未清空，已删除 %1 行：%2").arg(count).arg(error));
        m_reclaiming = ok;
    } else {
        if (!m_sweepTime.isValid())
            m_sweepTime = QDateTime::currentDateTimeUtc();
        int removed = 0;
        const bool ok = m_localStore->pruneBatch(m_sweepTime, removed, error);
        m_removedOldRows |= removed > 0;
        if (ok && removed == History::CleanupRows) {
            m_cleanupTimer->start(nextBatch);
            return;
        }
        const bool refreshed = !m_removedOldRows || refreshLocal();
        if (!refreshed)
            m_localTable->replace({});
        if (!ok)
            status(tr("本机历史自动清理未完成：%1").arg(error), true);
        else if (!refreshed)
            status(tr("超期记录已删除，列表暂未刷新。"), true);
        else if (m_maintenanceWarning) {
            m_cleanupHint->hide();
            m_cleanupHint->clear();
            m_maintenanceWarning = false;
        }
        m_sweepTime = {};
        m_removedOldRows = false;
        m_reclaiming = ok;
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
        m_mcuHint->setText(tr("本次导入未应用：%1").arg(imported.fatalError));
        return;
    }
    const auto summary = tr("读入 %1 行，跳过无法解析的 %2 行。")
        .arg(imported.records.size()).arg(imported.rejectedLines);
    const auto skipped = imported.fileErrors.isEmpty()
        ? QString() : tr(" 未读入文件：%1。").arg(imported.fileErrors.join(QStringLiteral("，")));
    if (imported.records.isEmpty()) {
        m_mcuHint->setText(tr("本次未找到完整记录，未保留上次结果。") + summary + skipped);
        return;
    }
    m_mcuTable->replace(std::move(imported.records));
    m_mcuHint->setText(summary + skipped + tr(" 时间沿用 MCU 写入值，固件未记录时区、CO 或状态。"));
}

void HistoryWidget::exportLocal()
{
    const QString filename = pickCsv(this, tr("导出本机历史"), QStringLiteral("local-history.csv"));
    if (filename.isEmpty())
        return;
    QString error;
    if (!m_localStore || !m_localStore->exportCsv(filename, error))
        QMessageBox::warning(this, tr("导出失败"), error);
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
        QMessageBox::warning(this, tr("导出失败"), error);
}
