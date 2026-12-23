#include "historydata.h"
#include <QElapsedTimer>
#include <QFile>
#include <QSemaphore>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>
#include <algorithm>
#include <limits>

class HistoryTest : public QObject
{
    Q_OBJECT
private:
    static QByteArray mcuLine(const QByteArray &timestamp = "2026-02-04 13:01:02")
    {
        return timestamp + ",-4,0,12,2,13,3,14,4,15,5,16,6,17,7,-32768,65535,-50\r\n";
    }
    static void write(const QString &path, const QByteArray &contents)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(contents), qint64(contents.size()));
    }
    static QByteArray read(const QString &path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
private slots:
    void historyPathIsRootedAndIndependent()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(History::localHistoryPath({}).isEmpty());
        QVERIFY(History::localHistoryPath(QStringLiteral("relative")).isEmpty());
        const QString app = dir.filePath(QStringLiteral("program"));
        const QString path = History::localHistoryPath(app);
        QCOMPARE(path, dir.filePath(QStringLiteral("program/data/history/history-v1.sqlite")));
        const QString old = dir.filePath(QStringLiteral("AppData/history-v1.sqlite"));
        QString error;
        History::LocalSample sample;
        sample.observedAt = QDateTime::currentDateTimeUtc();
        sample.detector = 1;
        sample.temperature = 25.5;
        {
            History::LocalStore prior(old);
            QVERIFY(prior.append(sample, error));
        }
        const auto original = read(old);
        QVERIFY(!original.isEmpty());
        {
            History::LocalStore store(path);
            QVERIFY2(store.isOpen(), qPrintable(store.openError()));
            QVERIFY(QFileInfo::exists(path));
            QVERIFY(store.recent(error).isEmpty());
            QVERIFY(store.append(sample, error));
            History::ClearProgress operation;
            QVERIFY(store.clearBatch(operation, error));
            QCOMPARE(operation.removed, qint64(1));
        }
        QCOMPARE(read(old), original);
        History::LocalStore reopened(path);
        QVERIFY(reopened.isOpen());
        QVERIFY(reopened.recent(error).isEmpty());
        QVERIFY(error.isEmpty());
    }

    void automaticBoundaryAndExport()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("local.sqlite");
        const auto csv = dir.filePath("local.csv");
        const auto now = QDateTime::fromString("2026-12-01T08:00:00.000+08:00", Qt::ISODateWithMs);
        const auto cutoff = now.toUTC().addDays(-30);
        QCOMPARE(History::RetentionDays, 30);
        QString error;
        {
            History::LocalStore store(path);
            QVERIFY(store.isOpen());
            History::LocalSample sample;
            sample.detector = 2;
            sample.temperature = 0;
            sample.observedAt = cutoff;
            QVERIFY(store.append(sample, error));
            sample.observedAt = cutoff.addMSecs(1);
            QVERIFY(store.append(sample, error));
            // Older records may arrive later; id order is not time order.
            sample.observedAt = cutoff.addMSecs(-1);
            for (int i = 0; i < History::CleanupRows; ++i)
                QVERIFY(store.append(sample, error));
            History::LocalSample gap;
            gap.streamGap = true;
            gap.statusText = "expired-gap";
            gap.observedAt = cutoff.addMSecs(-10);
            QVERIFY(store.append(gap, error));
            gap.statusText = "kept-gap";
            gap.observedAt = cutoff;
            QVERIFY(store.append(gap, error));

            int deleted = -1;
            QVERIFY(!store.pruneBatch({}, deleted, error));
            QCOMPARE(deleted, 0);
            QVERIFY(!error.isEmpty());
            QVERIFY2(store.pruneBatch(now, deleted, error), qPrintable(error));
            QCOMPARE(deleted, History::CleanupRows);
            QCOMPARE(store.recent(error).size(), 4);
            QVERIFY(store.pruneBatch(now, deleted, error));
            QCOMPARE(deleted, 1);
            QVERIFY(store.pruneBatch(now, deleted, error));
            QCOMPARE(deleted, 0);
            QVERIFY(store.exportCsv(csv, error));
            const auto bytes = read(csv);
            QVERIFY(bytes.contains("kept-gap"));
            QVERIFY(!bytes.contains("expired-gap"));
            QVERIFY(bytes.contains(cutoff.toString(Qt::ISODateWithMs).toUtf8()));
            QVERIFY(!bytes.contains(cutoff.addMSecs(-1).toString(Qt::ISODateWithMs).toUtf8()));
        }
        History::LocalStore next(path);
        const auto rows = next.recent(error);
        QVERIFY(error.isEmpty());
        QCOMPARE(rows.size(), 3);
        QCOMPARE(rows.last().observedAt, cutoff);
    }

    void indexCreationRetriesAfterAnotherWriterReleasesLock()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("local.sqlite");
        const auto now = QDateTime::currentDateTimeUtc();
        QString error;
        History::LocalSample row;
        row.detector = 1;
        row.temperature = 4;
        row.observedAt = now.addDays(-31);
        {
            History::LocalStore seed(path);
            QVERIFY(seed.append(row, error));
        }
        const auto connection = QStringLiteral("history-index-lock");
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery writer(db);
            QVERIFY(writer.exec("DROP INDEX sample_v1_utc")); // Pre-index database.
            QVERIFY(writer.exec("BEGIN IMMEDIATE"));
            History::LocalStore store(path);
            QVERIFY(store.isOpen());
            int removed = -1;
            QVERIFY(!store.pruneBatch(now, removed, error));
            QCOMPARE(removed, 0);
            QVERIFY(!error.isEmpty());
            QCOMPARE(store.recent(error).size(), 1);
            QVERIFY(writer.exec("ROLLBACK"));

            row.observedAt = now;
            QVERIFY(store.append(row, error));
            QVERIFY2(store.pruneBatch(now, removed, error), qPrintable(error));
            QCOMPARE(removed, 1);
            QVERIFY(writer.exec("SELECT COUNT(*) FROM sample_v1 INDEXED BY sample_v1_utc"));
            QVERIFY(writer.next());
            QCOMPARE(writer.value(0).toInt(), 1);
        }
        QSqlDatabase::removeDatabase(connection);
    }

    void manualBatchesKeepNewSamplesAndReuseEmptyStore()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QString error;
        const QString path = dir.filePath("snapshot.sqlite");
        History::LocalStore store(path);
        QVERIFY(store.isOpen());
        History::ClearProgress empty;
        QVERIFY(store.clearBatch(empty, error));
        QCOMPARE(empty.removed, qint64(0));
        QVERIFY(!empty.more);

        History::LocalSample sample;
        sample.observedAt = QDateTime::currentDateTimeUtc();
        sample.detector = 1;
        sample.temperature = 15;
        for (int i = 0; i < 2 * History::ManualCleanupRows; ++i)
            QVERIFY(store.append(sample, error));
        History::ClearProgress progress;
        QVERIFY2(store.clearBatch(progress, error), qPrintable(error));
        QVERIFY(progress.more);
        QCOMPARE(progress.removed, qint64(History::ManualCleanupRows));
        sample.temperature = 27;
        QVERIFY(store.append(sample, error));
        QVERIFY(store.clearBatch(progress, error));
        QVERIFY(!progress.more);
        QCOMPARE(progress.removed, qint64(2 * History::ManualCleanupRows));
        const auto remaining = store.recent(error);
        QCOMPARE(remaining.size(), 1);
        QCOMPARE(remaining.front().temperature.value_or(-1), 27.0);

        History::ClearProgress last;
        QVERIFY(store.clearBatch(last, error));
        QCOMPARE(last.removed, qint64(1));
        QVERIFY(store.append(sample, error)); // id 1 may be reused.
        QVERIFY(store.clearBatch(last, error));
        QCOMPARE(store.recent(error).size(), 1);
    }

    void manualClearStopsWhenAnotherWindowWrites()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("shared-clear.sqlite");
        History::LocalStore clearing(path);
        History::LocalStore writer(path);
        QVERIFY(clearing.isOpen());
        QVERIFY(writer.isOpen());
        QString error;
        History::LocalSample sample;
        sample.observedAt = QDateTime::currentDateTimeUtc();
        sample.detector = 1;
        sample.temperature = 15;
        for (int i = 0; i <= History::ManualCleanupRows; ++i)
            QVERIFY(clearing.append(sample, error));
        History::ClearProgress progress;
        QVERIFY2(clearing.clearBatch(progress, error), qPrintable(error));
        QVERIFY(progress.more);
        QCOMPARE(progress.removed, qint64(History::ManualCleanupRows));

        sample.temperature = 27;
        QVERIFY(writer.append(sample, error));
        QVERIFY(!clearing.clearBatch(progress, error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(progress.removed, qint64(History::ManualCleanupRows));
        const auto remaining = writer.recent(error);
        QCOMPARE(remaining.size(), 2);
        QVERIFY(std::any_of(remaining.cbegin(), remaining.cend(),
                           [](const auto &row) { return row.temperature == 27.0; }));
    }

    void sqliteReleasesFreePages()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QString error;
        for (const bool legacy : {false, true}) {
            const auto path = dir.filePath(legacy ? "old.sqlite" : "new.sqlite");
            if (legacy) {
                const QString connection = "history-legacy-fixture";
                {
                    auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
                    db.setDatabaseName(path);
                    QVERIFY(db.open());
                    QSqlQuery q(db);
                    QVERIFY(q.exec("PRAGMA auto_vacuum=NONE"));
                    QVERIFY(q.exec("CREATE TABLE sample_v1 (id INTEGER PRIMARY KEY, observed_utc TEXT NOT NULL,"
                                   " detector INTEGER NOT NULL, temperature REAL, smoke REAL, co REAL,"
                                   " status_code INTEGER, status_text TEXT NOT NULL)"));
                }
                QSqlDatabase::removeDatabase(connection);
            }
            History::LocalStore store(path);
            QVERIFY(store.isOpen());
            const QString connection = "history-bulk-fixture";
            {
                auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
                db.setDatabaseName(path);
                QVERIFY(db.open());
                QSqlQuery q(db);
                QVERIFY(q.exec("SELECT count(*) FROM sqlite_master WHERE type='index' AND name='sample_v1_utc'"));
                QVERIFY(q.next());
                QCOMPARE(q.value(0).toInt(), 1);
                QVERIFY(q.exec("WITH RECURSIVE seq(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM seq WHERE x<4096)"
                               " INSERT INTO sample_v1(observed_utc,detector,temperature,status_text)"
                               " SELECT '2025-01-01T00:00:00.000Z',1,x,hex(zeroblob(90)) FROM seq"));
            }
            QSqlDatabase::removeDatabase(connection);
            const qint64 before = QFileInfo(path).size();
            History::ClearProgress operation;
            do {
                QVERIFY2(store.clearBatch(operation, error), qPrintable(error));
            } while (operation.more);
            QCOMPARE(operation.removed, qint64(4096));
            bool more;
            int steps = 0;
            do {
                QVERIFY2(store.releasePages(more, error), qPrintable(error));
                QVERIFY(++steps < 128);
            } while (more);
            const auto after = QFileInfo(path).size();
            qInfo() << "legacy=" << legacy << "sqliteBytes=" << before << "->" << after
                    << "reclaimSteps=" << steps;
            QVERIFY(after < before);
            QVERIFY(store.recent(error).isEmpty());
            QVERIFY(error.isEmpty());
        }
    }

    void mcuActualFields()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString active = dir.filePath("data.log");
        const QString old = dir.filePath("data_94.log");
        write(active, mcuLine() + mcuLine("2025-02-29 14:30:01") +
              mcuLine().chopped(2)); // missing newline simulates interrupted transfer
        write(old, mcuLine("2024-02-29 03:03:01"));
        const auto parsed = History::importMcuLogs({active, old});
        QVERIFY(parsed.fatalError.isEmpty());
        QVERIFY(parsed.fileErrors.isEmpty());
        QCOMPARE(parsed.rejectedLines, 2);
        QCOMPARE(parsed.records.size(), 2);
        const auto &a = parsed.records.at(0);
        QCOMPARE(a.filename, QString("data.log"));
        QCOMPARE(a.line, 1);
        QCOMPARE(a.clockText, QString("2026-02-04 13:01:02"));
        QCOMPARE(a.detectorTemperature[0], -4);
        QCOMPARE(a.detectorTemperature[7], -32768);
        QCOMPARE(a.detectorSmoke[7], 65535);
        QCOMPARE(a.bmsTemperature, -50);
        QCOMPARE(parsed.records.at(1).filename, QString("data_94.log"));
        QString err;
        QVERIFY(History::exportMcuCsv(dir.filePath("mcu.csv"), parsed.records, err));
        const auto csv = read(dir.filePath("mcu.csv"));
        QVERIFY(csv.contains("\"mcu_time_local\""));
        QVERIFY(!csv.contains("\"co\""));
        QVERIFY(!csv.contains("status_code"));
        QVERIFY(csv.contains("\"-32768\",\"65535\",\"-50\""));
        QVERIFY(!History::exportMcuCsv(active, parsed.records, err));
        QCOMPARE(read(active), mcuLine() + mcuLine("2025-02-29 14:30:01") + mcuLine().chopped(2));
    }

    void mcuAcceptsSingleLeadingNulButRejectsBinaryOrUnknownRecords()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("data.log");
        const QByteArray nul(1, '\0');
        auto internal = mcuLine();
        internal.insert(internal.indexOf(',') + 1, nul);
        const auto legacy = mcuLine().split(',').mid(0, 14).join(",") + "\r\n";
        const auto raw = mcuLine() + nul + mcuLine() + nul + nul + mcuLine() +
                         internal + nul + legacy + nul + "\n" + nul;
        write(path, raw);
        const auto result = History::importMcuLogs({path});
        QCOMPARE(result.records.size(), 2);
        QCOMPARE(result.records.at(1).line, 2);
        QCOMPARE(result.records.at(1).detectorTemperature, result.records.at(0).detectorTemperature);
        QCOMPARE(result.rejectedLines, 5);
        QCOMPARE(read(path), raw);
    }

    void mcuRejectsOutOfRangeAndLongLines()
    {
        QTemporaryDir dir;
        const QString logfile = dir.filePath("data_0.log");
        auto invalid = mcuLine().replace("65535", "65536");
        auto suspect = mcuLine().replace("65535", "-1");
        write(logfile, invalid + suspect + QByteArray(600, 'x') + "\n" + mcuLine().replace("\r\n","\n"));
        const auto parsed = History::importMcuLogs({logfile, dir.filePath("data_95.log"), dir.filePath("not-data.log")});
        QCOMPARE(parsed.rejectedLines, 3);
        QCOMPARE(parsed.fileErrors.size(), 2);
        QCOMPARE(parsed.records.size(), 1);
        QCOMPARE(parsed.records.first().line, 4);
    }

    void localTrendRetainsZeroAndBreaksOnMissingAndStreamGap()
    {
        using namespace History;
        const auto base = QDateTime::fromString("2026-02-04T13:01:02Z", Qt::ISODate);
        auto row = [&](int seconds, int detector, std::optional<double> co) {
            LocalSample s;
            s.observedAt = base.addSecs(seconds);
            s.detector = detector;
            s.co = co;
            return s;
        };
        auto gap = row(5, 0, {});
        gap.streamGap = true;
        const auto trend = plotLocal({row(6, 1, 37), gap, row(4, 1, 23), row(3, 1, {}),
                                      row(2, 1, 14), row(1, 2, 91), row(0, 1, 0)},
                                     1, PlotField::Co);
        QCOMPARE(trend.size(), 4);
        QCOMPARE(trend[0][0].value, 0.0);
        QCOMPARE(trend[1][0].value, 14.0);
        QCOMPARE(trend[2][0].value, 23.0);
        QCOMPARE(trend[3][0].value, 37.0);
        QCOMPARE(trend[3][0].atMs, base.addSecs(6).toMSecsSinceEpoch());
        QVERIFY(plotLocal({row(0, 1, 0)}, 1, PlotField::BmsTemperature).isEmpty());
    }

    void mcuTrendPreservesRawFieldsAndDoesNotJoinFilesOrMissingRows()
    {
        using namespace History;
        QTemporaryDir dir;
        const auto active = dir.filePath("data.log");
        const auto rotated = dir.filePath("data_0.log");
        write(active, mcuLine() + mcuLine("2026-02-04 13:01:03") + "broken\n" +
                      mcuLine("2026-02-04 13:01:05"));
        write(rotated, mcuLine("2026-02-04 13:01:06") + mcuLine("2026-02-04 13:00:00"));
        const auto rows = importMcuLogs({active, rotated}).records;
        const auto trend = plotMcu(rows, 8, PlotField::Smoke);
        QCOMPARE(trend.size(), 4);
        QCOMPARE(trend[0].size(), 2);
        QCOMPARE(trend[0][0].value, 65535.0);
        QCOMPARE(trend[0][1].atMs - trend[0][0].atMs, 1000);
        QCOMPARE(plotMcu(rows, 1, PlotField::BmsTemperature).first().first().value, -50.0);
        QVERIFY(plotMcu(rows, 8, PlotField::Co).isEmpty());
    }

    void recentWaitsThroughShortOtherWriterTransaction()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("recent-wait.sqlite");
        QString error;
        History::LocalSample sample;
        sample.observedAt = QDateTime::currentDateTimeUtc();
        sample.detector = 1;
        sample.temperature = 18;
        History::LocalStore store(path);
        QVERIFY(store.isOpen());
        QVERIFY(store.append(sample, error));
        History::LocalStore reader(path);
        QVERIFY(reader.isOpen());

        QSemaphore locked;
        QString lockError;
        QThread *locker = QThread::create([&] {
            const QString connection = QStringLiteral("history-recent-lock");
            {
                auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
                db.setDatabaseName(path);
                if (!db.open()) {
                    lockError = QStringLiteral("open");
                } else {
                    QSqlQuery q(db);
                    if (!q.exec(QStringLiteral("BEGIN EXCLUSIVE"))) {
                        lockError = QStringLiteral("lock");
                    } else {
                        locked.release();
                        QThread::msleep(40);
                        q.exec(QStringLiteral("ROLLBACK"));
                    }
                    q.finish();
                    db.close();
                }
            }
            QSqlDatabase::removeDatabase(connection);
        });
        locker->start();
        QVERIFY(locked.tryAcquire(1, 2000));
        QElapsedTimer timer;
        timer.start();
        error.clear();
        const auto rows = reader.recent(error);
        const qint64 elapsed = timer.elapsed();
        locker->wait();
        delete locker;
        QVERIFY2(lockError.isEmpty(), qPrintable(lockError));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(rows.size(), 1);
        QVERIFY2(elapsed >= 15, qPrintable(QStringLiteral("elapsed %1 ms").arg(elapsed)));
        QVERIFY2(elapsed < 1000, qPrintable(QStringLiteral("elapsed %1 ms").arg(elapsed)));
    }

    void maintenanceErrorsAreChineseAndComplete()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("maintenance-cn.sqlite");
        QString error;
        History::LocalSample sample;
        sample.observedAt = QDateTime::currentDateTimeUtc().addDays(-31);
        sample.detector = 1;
        sample.temperature = 9;
        History::LocalStore store(path);
        QVERIFY(store.isOpen());
        QVERIFY(store.append(sample, error));
        const auto connection = QStringLiteral("maintenance-cn-lock");
        {
            auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery lock(db);
            QVERIFY(lock.exec(QStringLiteral("BEGIN EXCLUSIVE")));
            History::ClearProgress progress;
            error.clear();
            QVERIFY(!store.clearBatch(progress, error));
            QVERIFY(error.contains(QStringLiteral("清空")));
            QVERIFY(!error.contains(QStringLiteral("locked"), Qt::CaseInsensitive));
            QVERIFY(!error.contains(QStringLiteral("busy"), Qt::CaseInsensitive));
            int removed = 0;
            error.clear();
            QVERIFY(!store.pruneBatch(QDateTime::currentDateTimeUtc(), removed, error));
            QVERIFY(error.contains(QStringLiteral("清理")));
            QVERIFY(!error.contains(QStringLiteral("locked"), Qt::CaseInsensitive));
            bool more = false;
            error.clear();
            QVERIFY(!store.releasePages(more, error));
            QVERIFY(error.contains(QStringLiteral("数据库")) || error.contains(QStringLiteral("空间")));
            QVERIFY(!error.contains(QStringLiteral("locked"), Qt::CaseInsensitive));
            QVERIFY(lock.exec(QStringLiteral("ROLLBACK")));
        }
        QSqlDatabase::removeDatabase(connection);
    }

    void localPersistsAndExports()
    {
        QTemporaryDir dir;
        const auto db = dir.filePath("history.sqlite");
        const auto path = dir.filePath("local.csv");
        History::LocalSample sample;
        sample.observedAt = QDateTime::fromString("2026-02-04T13:01:02+08:00", Qt::ISODate);
        sample.detector = 8;
        sample.temperature = -1.25;
        sample.smoke = 0.0;
        sample.statusCode = 0;
        sample.statusText = QString::fromUtf8("正常, \"测试\"");
        QString error;
        {
            History::LocalStore history(db);
            QVERIFY2(history.isOpen(), qPrintable(history.openError()));
            QVERIFY2(history.append(sample, error), qPrintable(error));
            sample.statusText = "=SUM(1,2)";
            QVERIFY2(history.append(sample, error), qPrintable(error));
            sample.co = std::numeric_limits<double>::infinity();
            QVERIFY(!history.append(sample, error));
            sample.co.reset();
            sample.statusText.clear();
            QVERIFY(!history.append(sample, error)); // status code must have its text
            sample.statusCode.reset();
            sample.detector = 9;
            QVERIFY(!history.append(sample, error));
        }
        History::LocalStore history(db);
        QVERIFY(history.isOpen());
        const auto rows = history.recent(error);
        QCOMPARE(rows.size(), 2);
        QVERIFY(rows.first().smoke.has_value());
        QCOMPARE(*rows.first().smoke, 0.0);
        QVERIFY(!rows.first().co);
        QCOMPARE(rows.first().observedAt.toString(Qt::ISODate), QString("2026-02-04T05:01:02Z"));
        QVERIFY(history.exportCsv(path, error));
        const auto csv = read(path);
        QVERIFY(csv.startsWith("\xef\xbb\xbf\"time_utc\""));
        QVERIFY(csv.contains("\"co_ppm\",\"status_code\",\"status_text\""));
        QVERIFY(csv.contains("\"-1.25\",\"0\",\"\",\"0\",\"'=SUM(1,2)\""));
        QVERIFY(csv.contains(QString::fromUtf8("正常, \"\"测试\"\"").toUtf8()));
        QVERIFY(!history.exportCsv(db, error));
        QVERIFY(history.isOpen());
    }
};

QTEST_GUILESS_MAIN(HistoryTest)
#include "history_test.moc"
