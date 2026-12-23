#pragma once

#include <QDateTime>
#include <QSqlDatabase>
#include <QStringList>
#include <QVector>
#include <array>
#include <optional>

namespace History {
constexpr int DetectorCount = 8;
constexpr int LatestLocalRows = 1000;
constexpr int RetentionDays = 30;
constexpr int CleanupRows = 256;
constexpr int ManualCleanupRows = 1024;

struct ClearProgress {
    std::optional<qint64> through; // Frozen in the first write transaction.
    qint64 dataVersion = 0; // SQLite connection-local version of external commits.
    qint64 removed = 0;
    bool more = false;
};

QString localHistoryPath(const QString &applicationDirectory);
struct LocalSample {
    QDateTime observedAt; // PC acquisition time; stored as UTC.
    int detector = 0;    // One-based slot, 1–8; zero only for a gap marker.
    std::optional<double> temperature; // Celsius
    std::optional<double> smoke;       // mg/m³
    std::optional<double> co;          // ppm
    std::optional<quint16> statusCode;
    QString statusText;
    bool streamGap = false;
    qint64 rowId = 0; // Existing SQLite row key, populated on reads only.
};

class LocalStore final {
public:
    explicit LocalStore(const QString &path);
    ~LocalStore();
    LocalStore(const LocalStore &) = delete;
    LocalStore &operator=(const LocalStore &) = delete;

    bool isOpen() const;
    QString openError() const;
    bool append(const LocalSample &sample, QString &error);
    bool appendBatch(const QVector<LocalSample> &samples, QString &error);
    QVector<LocalSample> recent(QString &error) const;
    bool exportCsv(const QString &filename, QString &error) const;
    QString filePath() const;
    bool pruneBatch(const QDateTime &now, int &removed, QString &error);
    bool clearBatch(ClearProgress &progress, QString &error);
    bool releasePages(bool &more, QString &error);

private:
    bool ensureRetentionIndex(QString &error);

    QString m_connection;
    QString m_path;
    QString m_openError;
    QString m_maintenanceError;
    bool m_indexReady = false;
    QSqlDatabase m_db;
};

struct McuRecord {
    QString filename;
    qsizetype line = 0;
    QString clockText; // MCU local wall clock, no timezone is stored.
    std::array<qint16, DetectorCount> detectorTemperature{};
    std::array<quint16, DetectorCount> detectorSmoke{};
    qint16 bmsTemperature = 0;
};

struct McuImport {
    QVector<McuRecord> records;
    QStringList fileErrors;
    qsizetype rejectedLines = 0;
    QString fatalError;
};

enum class PlotField { Temperature, Smoke, Co, BmsTemperature };
struct PlotPoint {
    qint64 atMs;
    double value;
};
using PlotSeries = QVector<QVector<PlotPoint>>;
// Local rows are newest first, as returned by LocalStore::recent().
PlotSeries plotLocal(const QVector<LocalSample> &rows, int detector, PlotField field);
// MCU times are wall-clock values, not points on the local UTC timeline.
PlotSeries plotMcu(const QVector<McuRecord> &rows, int detector, PlotField field);

bool isValidLocalSample(const LocalSample &sample);
McuImport importMcuLogs(const QStringList &filenames);
bool exportMcuCsv(const QString &filename, const QVector<McuRecord> &records, QString &error);
QStringList localHeaders();
QStringList mcuHeaders();
QStringList localFields(const LocalSample &sample);
QStringList mcuFields(const McuRecord &record);
}
