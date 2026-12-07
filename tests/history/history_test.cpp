#include "historydata.h"
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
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
