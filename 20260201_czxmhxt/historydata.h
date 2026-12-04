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

struct LocalSample {
    QDateTime observedAt; // PC acquisition time; stored as UTC.
    int detector = 0;    // One-based slot, 1–8.
    std::optional<double> temperature; // Celsius
    std::optional<double> smoke;       // mg/m³
    std::optional<double> co;          // ppm
    std::optional<quint16> statusCode;
    QString statusText;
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
    QVector<LocalSample> recent(QString &error) const;
    bool exportCsv(const QString &filename, QString &error) const;
    QString filePath() const;

private:
    QString m_connection;
    QString m_openError;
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

McuImport importMcuLogs(const QStringList &filenames);
bool exportMcuCsv(const QString &filename, const QVector<McuRecord> &records, QString &error);
QStringList localHeaders();
QStringList mcuHeaders();
QStringList localFields(const LocalSample &sample);
QStringList mcuFields(const McuRecord &record);
}
