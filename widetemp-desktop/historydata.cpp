#include "historydata.h"

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>
#include <QTimeZone>
#include <QTemporaryFile>
#include <QUuid>
#include <cmath>
#include <limits>
#include <utility>

namespace {
bool writeCsvLine(QSaveFile &file, const QStringList &fields)
{
    static const QRegularExpression numeric(QStringLiteral(R"(^-?\d+(\.\d+)?([eE][+-]?\d+)?$)"));
    QByteArray line;
    for (qsizetype i = 0; i < fields.size(); ++i) {
        if (i > 0)
            line += ',';
        QString field = fields.at(i);
        // Treat spreadsheet formula-like text as literal. Signed numeric readings
        // remain numeric; text starting with a control character is escaped too.
        const auto trimmed = field.trimmed();
        if ((!trimmed.isEmpty() && QStringLiteral("=+-@").contains(trimmed.front()) &&
             !numeric.match(trimmed).hasMatch()) ||
            field.startsWith(QLatin1Char('\t')) || field.startsWith(QLatin1Char('\r')) ||
            field.startsWith(QLatin1Char('\n'))) {
            field.prepend(QLatin1Char('\''));
        }
        field.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        line += '"';
        line += field.toUtf8();
        line += '"';
    }
    line += "\r\n";
    return file.write(line) == line.size();
}

bool writeBom(QSaveFile &file)
{
    return file.write("\xef\xbb\xbf", 3) == 3;
}

QString optionalNumber(const std::optional<double> &n)
{
    return n ? QString::number(*n, 'g', 16) : QString();
}

bool validNumber(const std::optional<double> &number)
{
    return !number || std::isfinite(*number);
}

bool parseRecord(const QByteArray &raw, History::McuRecord &record)
{
    const auto values = raw.split(',');
    if (values.size() != 2 + History::DetectorCount * 2)
        return false;
    static const QRegularExpression stamp(QStringLiteral(
        R"(^[0-9]{4}-[0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}:[0-9]{2}$)"));
    record.clockText = QString::fromLatin1(values.at(0));
    if (!stamp.match(record.clockText).hasMatch() ||
        !QDate::fromString(record.clockText.left(10), QStringLiteral("yyyy-MM-dd")).isValid() ||
        !QTime::fromString(record.clockText.mid(11), QStringLiteral("HH:mm:ss")).isValid())
        return false;
    static const QRegularExpression signedDecimal(QStringLiteral(R"(^-?[0-9]+$)"));
    static const QRegularExpression unsignedDecimal(QStringLiteral(R"(^[0-9]+$)"));
    auto readSigned = [&](const QByteArray &field, qint16 &out) {
        bool ok = false;
        const int value = field.toInt(&ok, 10);
        if (!ok || value < std::numeric_limits<qint16>::min() ||
            value > std::numeric_limits<qint16>::max() ||
            !signedDecimal.match(QString::fromLatin1(field)).hasMatch())
            return false;
        out = qint16(value);
        return true;
    };
    for (int i = 0; i < History::DetectorCount; ++i) {
        if (!readSigned(values.at(1 + 2 * i), record.detectorTemperature[i]))
            return false;
        const auto field = values.at(2 + 2 * i);
        bool ok = false;
        const uint value = field.toUInt(&ok, 10);
        if (!ok || value > std::numeric_limits<quint16>::max() ||
            !unsignedDecimal.match(QString::fromLatin1(field)).hasMatch())
            return false;
        record.detectorSmoke[i] = quint16(value);
    }
    return readSigned(values.constLast(), record.bmsTemperature);
}
}

namespace History {
QStringList localHeaders()
{
    return {QStringLiteral("time_utc"), QStringLiteral("detector"), QStringLiteral("temperature_c"),
            QStringLiteral("smoke_mg_m3"), QStringLiteral("co_ppm"), QStringLiteral("status_code"),
            QStringLiteral("status_text")};
}

QStringList mcuHeaders()
{
    QStringList headers{QStringLiteral("source_file"), QStringLiteral("source_line"),
                        QStringLiteral("mcu_time_local")};
    for (int i = 1; i <= DetectorCount; ++i) {
        headers << QStringLiteral("detector_%1_temp_raw").arg(i)
                << QStringLiteral("detector_%1_smoke_raw").arg(i);
    }
    return headers << QStringLiteral("bms_temp_raw");
}

QStringList localFields(const LocalSample &sample)
{
    return {sample.observedAt.toUTC().toString(Qt::ISODateWithMs),
            sample.streamGap ? QString() : QString::number(sample.detector),
            optionalNumber(sample.temperature), optionalNumber(sample.smoke), optionalNumber(sample.co),
            sample.statusCode ? QString::number(*sample.statusCode) : QString(), sample.statusText};
}

QStringList mcuFields(const McuRecord &record)
{
    QStringList fields{record.filename, QString::number(record.line), record.clockText};
    for (int i = 0; i < DetectorCount; ++i)
        fields << QString::number(record.detectorTemperature[i]) << QString::number(record.detectorSmoke[i]);
    return fields << QString::number(record.bmsTemperature);
}

QString localHistoryPath(const QString &applicationDirectory)
{
    if (applicationDirectory.isEmpty() || !QDir::isAbsolutePath(applicationDirectory))
        return {}; // No accidental fallback to the process working directory.
    return QDir(applicationDirectory).absoluteFilePath(QStringLiteral("data/history/history-v1.sqlite"));
}

LocalStore::LocalStore(const QString &path)
    : m_connection(QUuid::createUuid().toString()), m_path(path)
{
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"))) {
        m_openError = QStringLiteral("Qt SQLite driver (QSQLITE) is unavailable.");
        return;
    }
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        m_openError = QStringLiteral("Cannot create the local history directory.");
        return;
    }
    // Even an existing, readable SQLite database needs a writable directory
    // for the rollback journal. Never redirect this data to a different path.
    const QFileInfo file(path);
    QTemporaryFile probe(file.absoluteDir().filePath(QStringLiteral(".history-write-XXXXXX")));
    if ((file.exists() && !file.isWritable()) || !probe.open()) {
        m_openError = QStringLiteral("Write access to the local history file or directory is required.");
        return;
    }
    const bool fresh = file.size() == 0;
    m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connection);
    m_db.setDatabaseName(path);
    if (!m_db.open()) {
        m_openError = m_db.lastError().text();
        return;
    }
    QSqlQuery q(m_db);
    // Incremental mode has to be selected before creating the first table.
    if (fresh && !q.exec(QStringLiteral("PRAGMA auto_vacuum=INCREMENTAL")))
        m_maintenanceError = q.lastError().text();
    if (!q.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS sample_v1 (id INTEGER PRIMARY KEY, observed_utc TEXT NOT NULL,"
            " detector INTEGER NOT NULL, temperature REAL, smoke REAL, co REAL, status_code INTEGER,"
            " status_text TEXT NOT NULL)"))) {
        m_openError = q.lastError().text();
        m_db.close();
        return;
    }
    // Try the one-time migration before acquisition. A busy writer must
    // neither disable collection nor permanently disable retention.
    QString deferredError;
    ensureRetentionIndex(deferredError);
}

LocalStore::~LocalStore()
{
    if (m_db.isValid()) {
        m_db.close();
        m_db = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_connection);
    }
}

bool LocalStore::isOpen() const { return m_db.isOpen(); }
QString LocalStore::openError() const { return m_openError; }
QString LocalStore::filePath() const { return m_path; }

bool LocalStore::append(const LocalSample &s, QString &error)
{
    error.clear();
    if (!isOpen()) {
        error = m_openError;
        return false;
    }
    const bool validGap = s.detector == 0 && !s.temperature && !s.smoke && !s.co &&
        !s.statusCode && !s.statusText.trimmed().isEmpty();
    const bool validSample = s.detector >= 1 && s.detector <= DetectorCount &&
        validNumber(s.temperature) && validNumber(s.smoke) && validNumber(s.co) &&
        (s.temperature || s.smoke || s.co || s.statusCode) &&
        (s.statusCode.has_value() != s.statusText.trimmed().isEmpty());
    if (!s.observedAt.isValid() || !(s.streamGap ? validGap : validSample) ||
        s.statusText.size() > 256) {
        error = QStringLiteral("Invalid local sample (missing value, time or status pair).");
        return false;
    }
    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "INSERT INTO sample_v1 (observed_utc,detector,temperature,smoke,co,status_code,status_text)"
            " VALUES (?,?,?,?,?,?,?)"))) {
        error = q.lastError().text();
        return false;
    }
    q.addBindValue(s.observedAt.toUTC().toString(Qt::ISODateWithMs));
    q.addBindValue(s.detector);
    auto bindDouble = [&](const std::optional<double> &v) { q.addBindValue(v ? QVariant(*v) : QVariant()); };
    bindDouble(s.temperature);
    bindDouble(s.smoke);
    bindDouble(s.co);
    q.addBindValue(s.statusCode ? QVariant(*s.statusCode) : QVariant());
    q.addBindValue(s.statusText.isNull() ? QStringLiteral("") : s.statusText);
    if (!q.exec()) {
        error = q.lastError().text();
        return false;
    }
    return true;
}

namespace {
// All maintenance runs on the owning Qt thread in short, non-reentrant steps.
// Do not let another writer stall the UI for SQLite's usual busy timeout, or
// change the busy policy of ordinary appends or exports.
class MaintenanceWindow {
public:
    explicit MaintenanceWindow(const QSqlDatabase &db) : query(db) {}
    bool enter(QString &error) {
        if (!query.exec(QStringLiteral("PRAGMA busy_timeout")) || !query.next()) {
            error = query.lastError().text();
            return false;
        }
        previous = query.value(0).toInt();
        query.finish();
        if (!query.exec(QStringLiteral("PRAGMA busy_timeout=0"))) {
            error = query.lastError().text();
            return false;
        }
        query.finish();
        return true;
    }
    ~MaintenanceWindow() {
        if (previous >= 0)
            query.exec(QStringLiteral("PRAGMA busy_timeout=%1").arg(previous));
    }
private:
    QSqlQuery query;
    int previous = -1;
};
}

bool LocalStore::ensureRetentionIndex(QString &error)
{
    if (m_indexReady)
        return true;
    MaintenanceWindow window(m_db);
    if (!window.enter(error))
        return false;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS sample_v1_utc ON sample_v1(observed_utc)"))) {
        error = q.lastError().text();
        return false;
    }
    m_indexReady = true;
    return true;
}

bool LocalStore::pruneBatch(const QDateTime &now, int &removed, QString &error)
{
    removed = 0;
    error.clear();
    if (!isOpen() || !m_maintenanceError.isEmpty() || !now.isValid()) {
        error = !isOpen() ? m_openError : !m_maintenanceError.isEmpty()
            ? m_maintenanceError : QStringLiteral("Invalid cleanup time.");
        return false;
    }
    // Retry failed setup once per sweep, never prune with an unindexed scan.
    if (!ensureRetentionIndex(error))
        return false;
    MaintenanceWindow window(m_db);
    if (!window.enter(error))
        return false;
    QSqlQuery q(m_db);
    // append() always writes ISODateWithMs in UTC. Keep the exact boundary,
    // and use sample time (not row order) for both readings and gap markers.
    if (!q.prepare(QStringLiteral(
          "DELETE FROM sample_v1 WHERE id IN (SELECT id FROM sample_v1 INDEXED BY sample_v1_utc"
          " WHERE observed_utc < ? ORDER BY observed_utc,id LIMIT ?)"))) {
        error = q.lastError().text();
        return false;
    }
    q.addBindValue(now.toUTC().addDays(-RetentionDays).toString(Qt::ISODateWithMs));
    q.addBindValue(CleanupRows);
    if (!q.exec()) {
        error = q.lastError().text();
        return false;
    }
    removed = q.numRowsAffected();
    return true;
}

bool LocalStore::clearBatch(ClearProgress &progress, QString &error)
{
    error.clear();
    if (!isOpen()) {
        error = m_openError;
        return false;
    }
    if (progress.through && !progress.more)
        return true;
    MaintenanceWindow window(m_db);
    if (!window.enter(error))
        return false;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        error = q.lastError().text();
        return false;
    }
    const auto fail = [&] {
        error = q.lastError().text();
        q.finish();
        m_db.rollback();
        return false;
    };
    if (!progress.through) {
        if (!q.exec(QStringLiteral("SELECT id,observed_utc FROM sample_v1 ORDER BY id DESC LIMIT 1")))
            return fail();
        if (q.next()) {
            progress.through = q.value(0).toLongLong();
            progress.lastTimestamp = q.value(1).toString();
        } else if (q.lastError().isValid()) {
            return fail();
        } else {
            progress.through = 0;
        }
        q.finish();
    } else {
        if (!q.prepare(QStringLiteral("SELECT observed_utc FROM sample_v1 WHERE id=?")))
            return fail();
        q.addBindValue(*progress.through);
        if (!q.exec())
            return fail();
        if (!q.next() || q.value(0).toString() != progress.lastTimestamp) {
            fail();
            error = QStringLiteral("History changed in another session. Please confirm again.");
            return false;
        }
        q.finish();
    }
    // Retain the largest existing id until the last batch. A new sample
    // cannot reuse an id in the cleared range while we yield to the UI.
    if (!q.prepare(QStringLiteral(
            "DELETE FROM sample_v1 WHERE id IN (SELECT id FROM sample_v1"
            " WHERE id <= ? ORDER BY id LIMIT ?)")))
        return fail();
    q.addBindValue(*progress.through);
    q.addBindValue(ManualCleanupRows);
    if (!q.exec())
        return fail();
    const int removed = q.numRowsAffected();
    // Check within the same transaction: even with an exact multiple of
    // ManualCleanupRows, a new id=1 after the final DELETE must not be deleted.
    if (!q.prepare(QStringLiteral("SELECT EXISTS(SELECT 1 FROM sample_v1 WHERE id <= ?)")))
        return fail();
    q.addBindValue(*progress.through);
    if (!q.exec() || !q.next())
        return fail();
    const bool more = q.value(0).toBool();
    q.finish();
    if (!q.exec(QStringLiteral("COMMIT")))
        return fail();
    progress.removed += removed;
    progress.more = more;
    return true;
}

bool LocalStore::releasePages(bool &more, QString &error)
{
    more = false;
    error.clear();
    if (!isOpen()) {
        error = m_openError;
        return false;
    }
    MaintenanceWindow window(m_db);
    if (!window.enter(error))
        return false;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("PRAGMA auto_vacuum")) || !q.next()) {
        error = q.lastError().text();
        return false;
    }
    const int mode = q.value(0).toInt();
    q.finish();
    if (mode == 1)
        return true; // FULL already reclaims at commit.
    if (mode == 0) {
        // Existing databases reuse freed pages. Convert only when empty:
        // never copy a populated history file during collection.
        if (!q.exec(QStringLiteral("SELECT EXISTS(SELECT 1 FROM sample_v1)")) || !q.next()) {
            error = q.lastError().text();
            return false;
        }
        const bool populated = q.value(0).toBool();
        q.finish();
        if (populated)
            return true;
        if (!q.exec(QStringLiteral("PRAGMA auto_vacuum=INCREMENTAL")) ||
            !q.exec(QStringLiteral("VACUUM"))) {
            error = q.lastError().text();
            return false;
        }
        return true;
    }
    if (!q.exec(QStringLiteral("PRAGMA freelist_count")) || !q.next()) {
        error = q.lastError().text();
        return false;
    }
    const int pages = q.value(0).toInt();
    q.finish();
    if (!pages)
        return true;
    // Qt's SQLite plugin may step a zero-column PRAGMA only once, even
    // with incremental_vacuum(N). Move one page per call and share a bounded
    // transaction. Check real progress before scheduling another pass.
    constexpr int pageBatch = 32;
    if (!m_db.transaction()) {
        error = m_db.lastError().text();
        return false;
    }
    for (int i = 0; i < qMin(pageBatch, pages); ++i) {
        if (!q.exec(QStringLiteral("PRAGMA incremental_vacuum(1)"))) {
            error = q.lastError().text();
            m_db.rollback();
            return false;
        }
        q.finish();
    }
    if (!m_db.commit()) {
        error = m_db.lastError().text();
        m_db.rollback();
        return false;
    }
    if (!q.exec(QStringLiteral("PRAGMA freelist_count")) || !q.next()) {
        error = q.lastError().text();
        return false;
    }
    const int remaining = q.value(0).toInt();
    if (remaining >= pages) {
        error = QStringLiteral("SQLite did not release pages.");
        return false;
    }
    more = remaining > 0;
    return true;
}

static LocalSample readLocalRow(const QSqlQuery &q)
{
    LocalSample s;
    s.observedAt = QDateTime::fromString(q.value(0).toString(), Qt::ISODateWithMs);
    s.detector = q.value(1).toInt();
    s.streamGap = s.detector == 0;
    if (!q.isNull(2)) s.temperature = q.value(2).toDouble();
    if (!q.isNull(3)) s.smoke = q.value(3).toDouble();
    if (!q.isNull(4)) s.co = q.value(4).toDouble();
    if (!q.isNull(5)) s.statusCode = quint16(q.value(5).toUInt());
    s.statusText = q.value(6).toString();
    s.rowId = q.value(7).toLongLong();
    return s;
}

static bool safeCsvDestination(const QString &name)
{
    return name.endsWith(QStringLiteral(".csv"), Qt::CaseInsensitive) && !QFileInfo(name).isSymLink();
}

static QString selectLocalRows()
{
    return QStringLiteral("SELECT observed_utc,detector,temperature,smoke,co,status_code,status_text,id FROM sample_v1");
}

QVector<LocalSample> LocalStore::recent(QString &error) const
{
    error.clear();
    if (!isOpen()) {
        error = m_openError;
        return {};
    }
    // Refresh may follow a failed cleanup, or race a new exclusive writer.
    // A busy read must not restore a multi-second GUI wait.
    MaintenanceWindow window(m_db);
    if (!window.enter(error))
        return {};
    QSqlQuery q(m_db);
    q.setForwardOnly(true);
    if (!q.exec(selectLocalRows() + QStringLiteral(" ORDER BY id DESC LIMIT %1").arg(LatestLocalRows))) {
        error = q.lastError().text();
        return {};
    }
    QVector<LocalSample> out;
    while (q.next())
        out.push_back(readLocalRow(q));
    if (q.lastError().isValid())
        error = q.lastError().text();
    return out;
}

bool LocalStore::exportCsv(const QString &filename, QString &error) const
{
    error.clear();
    if (!isOpen()) {
        error = m_openError;
        return false;
    }
    if (!safeCsvDestination(filename)) {
        error = QStringLiteral("Select a regular CSV export path (symbolic links are not accepted).");
        return false;
    }
    const QFileInfo dest(filename), source(filePath());
    if (dest.absoluteFilePath() == source.absoluteFilePath() ||
        (!dest.canonicalFilePath().isEmpty() && dest.canonicalFilePath() == source.canonicalFilePath())) {
        error = QStringLiteral("The history database cannot be used as the export file.");
        return false;
    }
    QSqlQuery q(m_db);
    q.setForwardOnly(true);
    if (!q.exec(selectLocalRows() + QStringLiteral(" ORDER BY id"))) {
        error = q.lastError().text();
        return false;
    }
    QSaveFile file(filename);
    if (!file.open(QIODevice::WriteOnly) || !writeBom(file) || !writeCsvLine(file, localHeaders())) {
        error = file.errorString();
        return false;
    }
    while (q.next()) {
        if (!writeCsvLine(file, localFields(readLocalRow(q)))) {
            error = file.errorString();
            return false;
        }
    }
    if (q.lastError().isValid()) {
        error = q.lastError().text();
        return false;
    }
    if (!file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}

namespace {
class SeriesBuilder {
public:
    void add(qint64 time, double value)
    {
        if (!current.isEmpty() && time < current.last().atMs)
            gap();
        current.push_back({time, value});
    }

    void gap()
    {
        if (current.isEmpty())
            return;
        series.push_back(std::move(current));
        current.clear();
    }

    PlotSeries take()
    {
        gap();
        return std::move(series);
    }

private:
    QVector<PlotPoint> current;
    PlotSeries series;
};
}

PlotSeries plotLocal(const QVector<LocalSample> &rows, int detector, PlotField field)
{
    if (detector < 1 || detector > DetectorCount || field == PlotField::BmsTemperature)
        return {};
    SeriesBuilder out;
    QDateTime batch;
    bool seen = false;
    for (auto it = rows.crbegin(); it != rows.crend(); ++it) {
        const auto &row = *it;
        if (row.streamGap) {
            out.gap();
            batch = {};
            seen = false;
            continue;
        }
        if (!row.observedAt.isValid())
            continue;
        if (row.observedAt != batch) {
            if (batch.isValid() && !seen)
                out.gap();
            batch = row.observedAt;
            seen = false;
        }
        if (row.detector != detector)
            continue;
        seen = true;
        const auto value = field == PlotField::Temperature ? row.temperature
                         : field == PlotField::Smoke ? row.smoke : row.co;
        if (!value || !std::isfinite(*value))
            out.gap();
        else
            out.add(row.observedAt.toMSecsSinceEpoch(), *value);
    }
    return out.take();
}

PlotSeries plotMcu(const QVector<McuRecord> &rows, int detector, PlotField field)
{
    if (field == PlotField::Co || detector < 1 || detector > DetectorCount)
        return {};
    SeriesBuilder out;
    const auto index = static_cast<size_t>(detector - 1);
    QString file;
    qsizetype lastLine = 0;
    for (const auto &row : rows) {
        if (row.filename != file || row.line != lastLine + 1)
            out.gap();
        file = row.filename;
        lastLine = row.line;
        // A neutral time spec maps the stored wall clock to plot coordinates
        // without using the host timezone or introducing DST conversions.
        const QDateTime clock(QDate::fromString(row.clockText.left(10), QStringLiteral("yyyy-MM-dd")),
                              QTime::fromString(row.clockText.mid(11), QStringLiteral("HH:mm:ss")),
                              QTimeZone::utc());
        if (!clock.isValid()) {
            out.gap();
            continue;
        }
        const double value = field == PlotField::Temperature ? row.detectorTemperature[index]
                           : field == PlotField::Smoke ? row.detectorSmoke[index] : row.bmsTemperature;
        out.add(clock.toMSecsSinceEpoch(), value);
    }
    return out.take();
}

McuImport importMcuLogs(const QStringList &filenames)
{
    static const QRegularExpression name(QStringLiteral(R"(^data(?:_(?:[0-9]|[1-8][0-9]|9[0-4]))?\.log$)"));
    constexpr qint64 MaxFileBytes = 2 * 1024 * 1024;
    constexpr qint64 MaxTotalBytes = 16 * 1024 * 1024;
    constexpr qsizetype MaxFiles = 96;
    constexpr int MaxRecords = 50000;
    constexpr qint64 MaxLineBytes = 256; // Firmware's line buffer is 256 bytes.
    McuImport out;
    if (filenames.size() > MaxFiles) {
        out.fatalError = QStringLiteral("Choose at most 96 MCU files per import.");
        return out;
    }
    qint64 bytes = 0;
    for (const QString &path : filenames) {
        const QFileInfo info(path);
        if (!name.match(info.fileName()).hasMatch() || !info.isFile() || info.size() > MaxFileBytes) {
            out.fileErrors << info.fileName();
            continue;
        }
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            out.fileErrors << info.fileName();
            continue;
        }
        qsizetype lineNumber = 0;
        bool droppingLongLine = false;
        while (!f.atEnd()) {
            auto line = f.readLine(MaxLineBytes + 1);
            if (line.isEmpty() && f.error() != QFileDevice::NoError) {
                out.fileErrors << info.fileName();
                break;
            }
            bytes += line.size();
            if (bytes > MaxTotalBytes) {
                out.fatalError = QStringLiteral("The selected MCU files exceed the 16 MiB import limit.");
                return out;
            }
            if (!droppingLongLine)
                ++lineNumber;
            if (!line.endsWith('\n')) {
                if (!droppingLongLine)
                    ++out.rejectedLines;
                droppingLongLine = !f.atEnd();
                continue;
            }
            if (droppingLongLine) {
                droppingLongLine = false;
                continue;
            }
            line.chop(1);
            if (line.endsWith('\r')) line.chop(1);
            // Observed MCU files can have one separator NUL before a record.
            // Keep strict validation for everything after that one byte.
            if (line.startsWith('\0')) line.remove(0, 1);
            if (line.contains('\0')) {
                ++out.rejectedLines;
                continue;
            }
            McuRecord row;
            row.filename = info.fileName();
            row.line = lineNumber;
            if (!parseRecord(line, row)) {
                ++out.rejectedLines;
                continue;
            }
            if (out.records.size() >= MaxRecords) {
                out.fatalError = QStringLiteral("The MCU import exceeds 50,000 records.");
                return out;
            }
            out.records.push_back(row);
        }
    }
    return out;
}

bool exportMcuCsv(const QString &filename, const QVector<McuRecord> &records, QString &error)
{
    error.clear();
    if (!safeCsvDestination(filename)) {
        error = QStringLiteral("Select a regular CSV export path (symbolic links are not accepted).");
        return false;
    }
    QSaveFile file(filename);
    if (!file.open(QIODevice::WriteOnly) || !writeBom(file) || !writeCsvLine(file, mcuHeaders())) {
        error = file.errorString();
        return false;
    }
    for (const auto &record : records) {
        if (!writeCsvLine(file, mcuFields(record))) {
            error = file.errorString();
            return false;
        }
    }
    if (!file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}
}
