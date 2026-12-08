#pragma once

#include "historydata.h"
namespace DetectorTelemetry { struct Snapshot; }
#include <QWidget>
#include <memory>

class QLabel;
class QTableView;
class QTimer;
class HistoryLocalTable;
class HistoryMcuTable;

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

private:
    void refreshLocal();
    void importMcuFiles();
    void exportLocal();
    void exportMcu();

    HistoryLocalTable *m_localTable;
    QTableView *m_localView = nullptr;
    HistoryMcuTable *m_mcuTable;
    QLabel *m_localHint;
    QLabel *m_mcuHint;
    QTimer *m_refreshTimer;
    std::unique_ptr<History::LocalStore> m_localStore;
    bool m_gotLocalSample = false;
    bool m_detectorStreamRecorded = false;
    bool m_appendError = false;
};
