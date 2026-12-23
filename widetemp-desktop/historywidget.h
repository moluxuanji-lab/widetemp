#pragma once

#include "historydata.h"
namespace DetectorTelemetry { struct Snapshot; }
#include <QWidget>
#include <memory>

class QLabel;
class QTableView;
class QThread;
class QTimer;
class QPushButton;
class HistoryLocalTable;
class HistoryMcuTable;
class HistoryWriterWorker;

class HistoryWidget final : public QWidget
{
public:
    explicit HistoryWidget(QWidget *parent = nullptr, const QString &databasePath = {});
    ~HistoryWidget() override;

    // Connect only to the validated detector-card producer. Must be invoked on
    // this widget's thread; missing/invalid readings must be std::nullopt.
    bool appendLocalSample(const History::LocalSample &sample);
    void recordDetectorSnapshot(const DetectorTelemetry::Snapshot &snapshot);
    void recordDetectorGap(const QDateTime &atUtc);
    bool flushPendingWrites(int timeoutMs = 5000);

private:
    bool enqueueBatch(QVector<History::LocalSample> batch);
    void onBatchWritten(bool ok, int dataBatches, int gapBatches, bool lastEventWasGap,
                        const QString &error, quint64 lostRows);
    bool pauseWriterForMaintenance(int timeoutMs);
    void resumeWriterAfterMaintenance();
    bool refreshLocal();
    void confirmClear();
    void cleanupStep();
    void importMcuFiles();
    void exportLocal();
    void exportMcu();

    HistoryLocalTable *m_localTable;
    QTableView *m_localView = nullptr;
    HistoryMcuTable *m_mcuTable;
    QLabel *m_localHint;
    QLabel *m_mcuHint;
    QTimer *m_refreshTimer;
    QTimer *m_cleanupTimer;
    QPushButton *m_clearButton;
    QLabel *m_cleanupHint;
    std::optional<History::ClearProgress> m_clear;
    QDateTime m_sweepTime;
    bool m_reclaiming = false;
    bool m_removedOldRows = false;
    bool m_maintenanceWarning = false;
    std::unique_ptr<History::LocalStore> m_localStore;
    QThread *m_writerThread = nullptr;
    HistoryWriterWorker *m_writer = nullptr;
    bool m_maintenancePaused = false;
    int m_pendingDataBatches = 0;
    int m_pendingGapEvents = 0;
    bool m_deferredDetectorGap = false;
    QDateTime m_deferredGapAt;
    quint64 m_lostLocalRows = 0;
    bool m_gotLocalSample = false;
    bool m_detectorStreamRecorded = false;
    bool m_appendError = false;
};
