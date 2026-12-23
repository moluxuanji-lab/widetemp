#include "historydata.h"

#include <QDebug>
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
        qWarning() << "[History] Qt SQLite driver (QSQLITE) is unavailable.";
        m_openError = QStringLiteral("本机历史数据库驱动不可用。");
        return;
    }
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        qWarning() << "[History] Cannot create local history directory:" << path;
        m_openError = QStringLiteral("无法创建本机历史目录。");
        return;
    }
    // Even an existing, readable SQLite database needs a writable directory
    // for the rollback journal. Never redirect this data to a different path.
    const QFileInfo file(path);
    QTemporaryFile probe(file.absoluteDir().filePath(QStringLiteral(".history-write-XXXXXX")));
    if ((file.exists() && !file.isWritable()) || !probe.open()) {
        qWarning() << "[History] Directory/file not writable:" << path;
        m_openError = QStringLiteral("本机历史目录或文件没有写入权限。");
        return;
    }
    const bool fresh = file.size() == 0;
    m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connection);
    m_db.setDatabaseName(path);
    if (!m_db.open()) {
        qWarning() << "[History] Failed to open SQLite DB:" << m_db.lastError().text();
        m_openError = QStringLiteral("无法打开本机历史数据库，详情已写入日志。");
        return;
    }
    QSqlQuery q(m_db);
    // Incremental mode has to be selected before creating the first table.
    if (fresh && !q.exec(QStringLiteral("PRAGMA auto_vacuum=INCREMENTAL"))) {
        qWarning() << "[History] Failed to set auto_vacuum=INCREMENTAL:" << q.lastError().text();
        m_maintenanceError = QStringLiteral("数据库空间回收模式初始化失败，详情已写入日志。");
    }
    if (!q.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS sample_v1 (id INTEGER PRIMARY KEY, observed_utc TEXT NOT NULL,"
            " detector INTEGER NOT NULL, temperature REAL, smoke REAL, co REAL, status_code INTEGER,"
            " status_text TEXT NOT NULL)"))) {
        qWarning() << "[History] Failed to create sample_v1 table:" << q.lastError().text();
        m_openError = QStringLiteral("本机历史数据表初始化失败，详情已写入日志。");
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

bool isValidLocalSample(const LocalSample &s)
{
    const bool validGap = s.detector == 0 && !s.temperature && !s.smoke && !s.co &&
        !s.statusCode && !s.statusText.trimmed().isEmpty();
    const bool validSample = s.detector >= 1 && s.detector <= DetectorCount &&
        validNumber(s.temperature) && validNumber(s.smoke) && validNumber(s.co) &&
        (s.temperature || s.smoke || s.co || s.statusCode) &&
        (s.statusCode.has_value() != s.statusText.trimmed().isEmpty());
    return s.observedAt.isValid() && (s.streamGap ? validGap : validSample) &&
        s.statusText.size() <= 256;
}

bool LocalStore::append(const LocalSample &s, QString &error)
{
    return appendBatch({s}, error);
}

bool LocalStore::appendBatch(const QVector<LocalSample> &samples, QString &error)
{
    error.clear();
    if (!isOpen()) {
        error = m_openError;
        return false;
    }
    if (samples.isEmpty())
        return true;
    for (const auto &s : samples) {
        if (!isValidLocalSample(s)) {
            qWarning() << "[History] Invalid local sample rejected: detector=" << s.detector
                       << "validTime=" << s.observedAt.isValid();
            error = QStringLiteral("本机采样记录无效（缺少时间、数值或状态配对）。");
            return false;
        }
    }
    if (!m_db.transaction()) {
        qWarning() << "[History] Failed to begin transaction:" << m_db.lastError().text();
        error = QStringLiteral("写入本机历史失败，数据库正忙或不可写。");
        return false;
    }
    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "INSERT INTO sample_v1 (observed_utc,detector,temperature,smoke,co,status_code,status_text)"
            " VALUES (?,?,?,?,?,?,?)"))) {
        qWarning() << "[History] Failed to prepare INSERT:" << q.lastError().text();
        m_db.rollback();
        error = QStringLiteral("写入本机历史失败，详情已写入日志。");
        return false;
    }
    const auto bindDouble = [&](const std::optional<double> &v) {
        q.addBindValue(v ? QVariant(*v) : QVariant());
    };
    for (const auto &s : samples) {
        q.addBindValue(s.observedAt.toUTC().toString(Qt::ISODateWithMs));
        q.addBindValue(s.detector);
        bindDouble(s.temperature);
        bindDouble(s.smoke);
        bindDouble(s.co);
        q.addBindValue(s.statusCode ? QVariant(*s.statusCode) : QVariant());
        q.addBindValue(s.statusText.isNull() ? QStringLiteral("") : s.statusText);
        if (!q.exec()) {
            qWarning() << "[History] INSERT failed:" << q.lastError().text();
            q.finish();
            m_db.rollback();
            error = QStringLiteral("写入本机历史失败，请检查权限或磁盘空间。");
            return false;
        }
        q.finish();
    }
    if (!m_db.commit()) {
        qWarning() << "[History] COMMIT failed:" << m_db.lastError().text();
        m_db.rollback();
        error = QStringLiteral("提交本机历史事务失败，请检查权限或磁盘空间。");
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
    explicit MaintenanceWindow(const QSqlDatabase &db, int busyTimeoutMs = 0)
        : query(db), m_busyTimeoutMs(qMax(0, busyTimeoutMs)) {}
    bool enter(QString &error) {
        if (!query.exec(QStringLiteral("PRAGMA busy_timeout")) || !query.next()) {
            qWarning() << "[History] Failed to read SQLite busy_timeout:" << query.lastError().text();
            error = QStringLiteral("无法读取数据库忙等待设置，详情已写入日志。");
            return false;
        }
        previous = query.value(0).toInt();
        query.finish();
        if (!query.exec(QStringLiteral("PRAGMA busy_timeout=%1").arg(m_busyTimeoutMs))) {
            qWarning() << "[History] Failed to set SQLite busy_timeout:" << query.lastError().text();
            error = QStringLiteral("无法调整数据库忙等待设置，详情已写入日志。");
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
    int m_busyTimeoutMs = 0;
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
        qWarning() << "[History] Failed to create retention index:" << q.lastError().text();
        error = QStringLiteral("初始化本机历史维护索引失败，详情已写入日志。");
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
            ? m_maintenanceError : QStringLiteral("清理时间无效。");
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
        qWarning() << "[History] Failed to prepare retention cleanup:" << q.lastError().text();
        error = QStringLiteral("准备本机历史自动清理失败，详情已写入日志。");
        return false;
    }
    q.addBindValue(now.toUTC().addDays(-RetentionDays).toString(Qt::ISODateWithMs));
    q.addBindValue(CleanupRows);
    if (!q.exec()) {
        qWarning() << "[History] Retention cleanup failed:" << q.lastError().text();
        error = QStringLiteral("本机历史自动清理失败，详情已写入日志。");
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
        qWarning() << "[History] clearBatch BEGIN IMMEDIATE failed:" << q.lastError().text();
        error = QStringLiteral("无法开始清空本机历史，数据库正忙或不可写，详情已写入日志。");
        return false;
    }
    const auto fail = [&] {
        qWarning() << "[History] clearBatch query failed:" << q.lastError().text();
        error = QStringLiteral("清空本机历史失败，详情已写入日志。");
        q.finish();
        m_db.rollback();
        return false;
    };
    // Under the writer lock, stop if another connection committed since the
    // first batch. A deleted boundary row might otherwise be reused.
    if (!q.exec(QStringLiteral("PRAGMA data_version")) || !q.next())
        return fail();
    const qint64 version = q.value(0).toLongLong();
    q.finish();
    if (progress.through && version != progress.dataVersion) {
        q.finish();
        m_db.rollback();
        error = QStringLiteral("其他会话已修改本机历史，请重新确认后再清空。");
        return false;
    }
    if (!progress.through) {
        if (!q.exec(QStringLiteral("SELECT COALESCE(MAX(id), 0) FROM sample_v1")) || !q.next())
            return fail();
        progress.through = q.value(0).toLongLong();
        progress.dataVersion = version;
        q.finish();
    }
    // Deletion is ordered by id, so same-connection appends get larger ids
    // while a batch still leaves any rows inside the snapshot.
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
        qWarning() << "[History] releasePages auto_vacuum query failed:" << q.lastError().text();
        error = QStringLiteral("读取数据库空间回收模式失败，详情已写入日志。");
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
            qWarning() << "[History] releasePages emptiness query failed:" << q.lastError().text();
            error = QStringLiteral("检查本机历史数据失败，详情已写入日志。");
            return false;
        }
        const bool populated = q.value(0).toBool();
        q.finish();
        if (populated)
            return true;
        if (!q.exec(QStringLiteral("PRAGMA auto_vacuum=INCREMENTAL")) ||
            !q.exec(QStringLiteral("VACUUM"))) {
            qWarning() << "[History] releasePages mode conversion failed:" << q.lastError().text();
            error = QStringLiteral("初始化数据库空间回收模式失败，详情已写入日志。");
            return false;
        }
        return true;
    }
    if (!q.exec(QStringLiteral("PRAGMA freelist_count")) || !q.next()) {
        qWarning() << "[History] releasePages freelist query failed:" << q.lastError().text();
        error = QStringLiteral("读取数据库空闲页数量失败，详情已写入日志。");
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
        qWarning() << "[History] releasePages begin transaction failed:" << m_db.lastError().text();
        error = QStringLiteral("无法开始整理数据库空间，详情已写入日志。");
        return false;
    }
    for (int i = 0; i < qMin(pageBatch, pages); ++i) {
        if (!q.exec(QStringLiteral("PRAGMA incremental_vacuum(1)"))) {
            qWarning() << "[History] releasePages incremental_vacuum failed:" << q.lastError().text();
            error = QStringLiteral("整理数据库空间失败，详情已写入日志。");
            m_db.rollback();
            return false;
        }
        q.finish();
    }
    if (!m_db.commit()) {
        qWarning() << "[History] releasePages commit failed:" << m_db.lastError().text();
        error = QStringLiteral("提交数据库空间整理失败，详情已写入日志。");
        m_db.rollback();
        return false;
    }
    if (!q.exec(QStringLiteral("PRAGMA freelist_count")) || !q.next()) {
        qWarning() << "[History] releasePages final freelist query failed:" << q.lastError().text();
        error = QStringLiteral("检查数据库空间整理结果失败，详情已写入日志。");
        return false;
    }
    const int remaining = q.value(0).toInt();
    if (remaining >= pages) {
        qWarning() << "[History] SQLite incremental_vacuum made no progress; remaining=" << remaining;
        error = QStringLiteral("数据库未能释放空闲页，请稍后重试。");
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
    // Allow a short wait so the writer's own commit does not flash a transient
    // read error, while an external long lock still cannot stall the GUI.
    constexpr int recentBusyTimeoutMs = 100;
    MaintenanceWindow window(m_db, recentBusyTimeoutMs);
    if (!window.enter(error))
        return {};
    QSqlQuery q(m_db);
    q.setForwardOnly(true);
    if (!q.exec(selectLocalRows() + QStringLiteral(" ORDER BY id DESC LIMIT %1").arg(LatestLocalRows))) {
        qWarning() << "[History] recent() query failed:" << q.lastError().text();
        error = QStringLiteral("读取本机历史失败，详情已写入日志。");
        return {};
    }
    QVector<LocalSample> out;
    while (q.next())
        out.push_back(readLocalRow(q));
    if (q.lastError().isValid()) {
        qWarning() << "[History] recent() fetch failed:" << q.lastError().text();
        error = QStringLiteral("读取本机历史失败，详情已写入日志。");
    }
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
        error = QStringLiteral("请选择常规的 CSV 文件路径（不支持符号链接）。");
        return false;
    }
    const QFileInfo dest(filename), source(filePath());
    if (dest.absoluteFilePath() == source.absoluteFilePath() ||
        (!dest.canonicalFilePath().isEmpty() && dest.canonicalFilePath() == source.canonicalFilePath())) {
        error = QStringLiteral("不能将本机历史数据库本身作为导出文件。");
        return false;
    }
    QSqlQuery q(m_db);
    q.setForwardOnly(true);
    if (!q.exec(selectLocalRows() + QStringLiteral(" ORDER BY id"))) {
        qWarning() << "[History] exportCsv query failed:" << q.lastError().text();
        error = QStringLiteral("读取本机历史数据失败，无法导出 CSV。");
        return false;
    }
    QSaveFile file(filename);
    if (!file.open(QIODevice::WriteOnly) || !writeBom(file) || !writeCsvLine(file, localHeaders())) {
        qWarning() << "[History] exportCsv open/header failed:" << file.errorString();
        error = QStringLiteral("无法写入 CSV 文件，请检查路径与权限。");
        return false;
    }
    while (q.next()) {
        if (!writeCsvLine(file, localFields(readLocalRow(q)))) {
            qWarning() << "[History] exportCsv write failed:" << file.errorString();
            error = QStringLiteral("写入 CSV 数据失败，请检查磁盘空间。");
            return false;
        }
    }
    if (q.lastError().isValid()) {
        qWarning() << "[History] exportCsv fetch failed:" << q.lastError().text();
        error = QStringLiteral("读取本机历史数据失败，导出已中止。");
        return false;
    }
    if (!file.commit()) {
        qWarning() << "[History] exportCsv commit failed:" << file.errorString();
        error = QStringLiteral("保存 CSV 文件失败，请检查路径与权限。");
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
        out.fatalError = QStringLiteral("单次最多导入 96 个 MCU 日志文件。");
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
                out.fatalError = QStringLiteral("所选 MCU 日志总大小超过 16 MiB 上限。");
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
                out.fatalError = QStringLiteral("MCU 日志记录数超过 50,000 条上限。");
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
        error = QStringLiteral("请选择常规的 CSV 文件路径（不支持符号链接）。");
        return false;
    }
    QSaveFile file(filename);
    if (!file.open(QIODevice::WriteOnly) || !writeBom(file) || !writeCsvLine(file, mcuHeaders())) {
        qWarning() << "[History] exportMcuCsv open/header failed:" << file.errorString();
        error = QStringLiteral("无法写入 CSV 文件，请检查路径与权限。");
        return false;
    }
    for (const auto &record : records) {
        if (!writeCsvLine(file, mcuFields(record))) {
            qWarning() << "[History] exportMcuCsv write failed:" << file.errorString();
            error = QStringLiteral("写入 CSV 数据失败，请检查磁盘空间。");
            return false;
        }
    }
    if (!file.commit()) {
        qWarning() << "[History] exportMcuCsv commit failed:" << file.errorString();
        error = QStringLiteral("保存 CSV 文件失败，请检查路径与权限。");
        return false;
    }
    return true;
}
}
