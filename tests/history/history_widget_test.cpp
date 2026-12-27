#include "historywidget.h"
#if __has_include("detectortelemetry.h")
#include "detectortelemetry.h"
#endif
#include <QComboBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimer>
#include <QLabel>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QtTest>

class HistoryWidgetTest : public QObject {
    Q_OBJECT
private:
    QTemporaryDir m_settings;

    static bool chooseClear(QPushButton *button, bool confirm)
    {
        bool checked = false;
        QTimer::singleShot(0, button, [&checked, confirm] {
            auto box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            auto cancel = box->button(QMessageBox::Cancel);
            checked = cancel && box->defaultButton() == cancel && box->escapeButton() == cancel
                    && box->informativeText().contains(QStringLiteral("local.sqlite"))
                    && box->informativeText().contains(QStringLiteral("共用"));
            if (confirm) {
                for (auto item : box->buttons()) {
                    if (box->buttonRole(item) == QMessageBox::DestructiveRole) {
                        item->click();
                        return;
                    }
                }
                checked = false;
            }
            box->reject();
        });
        button->click();
        return checked;
    }

    static void createTrigger(const QString &path, const QString &name, const QString &sql)
    {
        const QString connection = QStringLiteral("history-trigger-") + name;
        {
            auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY2(q.exec(sql), qPrintable(q.lastError().text()));
            db.close();
        }
        QSqlDatabase::removeDatabase(connection);
    }

    static bool hasLabelContaining(const HistoryWidget &widget, const QString &text)
    {
        for (const auto *label : widget.findChildren<QLabel *>())
            if (label->text().contains(text))
                return true;
        return false;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_settings.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
    }

    void unavailableDirectoryDoesNotBlockOtherPage()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile occupied(dir.filePath("data"));
        QVERIFY(occupied.open(QIODevice::WriteOnly));
        occupied.close();
        const auto path = History::localHistoryPath(dir.path());
        HistoryWidget widget(nullptr, path);
        auto clear = widget.findChild<QPushButton *>("clearLocalHistory");
        QVERIFY(clear && !clear->isEnabled());
        auto tabs = widget.findChild<QTabWidget *>();
        auto *mcu = widget.findChild<QWidget *>("historyMcuTab");
        auto *warning = widget.findChild<QLabel *>("historyRecordingStatus");
        QVERIFY(tabs && mcu && warning);
        widget.show();
        QCOMPARE(tabs->currentWidget()->objectName(), QStringLiteral("historyLiveTab"));
        QTRY_VERIFY(warning->isVisible());
        QVERIFY(warning->text().contains(QStringLiteral("不会保存")));
        QVERIFY(tabs->indexOf(mcu) >= 0 && tabs->isTabEnabled(tabs->indexOf(mcu)));
        tabs->setCurrentWidget(mcu);
        auto *importButton = mcu->findChild<QPushButton *>("importMcuLogs");
        QVERIFY(importButton && importButton->isEnabled() && importButton->isVisible());
        QVERIFY(warning->isVisible());
        bool message = false;
        for (auto label : widget.findChildren<QLabel *>())
            message |= label->text().contains(QDir::toNativeSeparators(path))
                    && label->text().contains(QStringLiteral("权限"));
        QVERIFY(message);
        QVERIFY(!widget.appendLocalSample({}));
        QVERIFY(!QFileInfo::exists(path));
    }

    void asyncBatchWriteAndChineseErrors()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("async.sqlite");
        HistoryWidget widget(nullptr, path);
        auto local = widget.findChild<QTabWidget *>()->widget(1);
        auto table = local->findChild<QTableView *>();
        QVERIFY(table);
        QCOMPARE(table->horizontalHeader()->sectionResizeMode(6), QHeaderView::Stretch);
        for (auto *lbl : widget.findChildren<QLabel *>())
            QVERIFY(!lbl->text().contains(QStringLiteral("卡片")));

#if __has_include("detectortelemetry.h")
        using namespace DetectorTelemetry;
        QElapsedTimer elapsed;
        const auto base = QDateTime::currentDateTimeUtc().addSecs(-120);
        elapsed.start();
        for (int s = 0; s < 60; ++s) {
            Snapshot snap;
            snap.receivedUtc = base.addSecs(s);
            snap.detectorCount = 8;
            for (int d = 0; d < 8; ++d)
                snap.detectors[static_cast<size_t>(d)] = {
                    LinkState::Online, true,
                    static_cast<qint16>(20 + d), quint16(10), static_cast<quint16>(d), quint16(0)};
            widget.recordDetectorSnapshot(snap);
        }
        // Enqueue on the GUI thread stays lightweight; only snapshot handoff is
        // measured, not SQLite I/O or widget construction.
        const qint64 enqueueMs = elapsed.elapsed();
        QVERIFY2(enqueueMs < 500, qPrintable(QStringLiteral("enqueue took %1 ms").arg(enqueueMs)));
        QVERIFY(widget.flushPendingWrites(5000));
        History::LocalStore reader(path);
        QString error;
        const auto rows = reader.recent(error);
        QVERIFY(error.isEmpty());
        QCOMPARE(rows.size(), 480);
        QCOMPARE(rows.first().observedAt, base.addSecs(59));
        QCOMPARE(rows.first().detector, 8);
        QCOMPARE(rows.first().temperature, 27.0);
        QCOMPARE(rows.first().smoke, 10.0);
        QCOMPARE(rows.first().co, 7.0);
        QCOMPARE(rows.first().statusCode, quint16(0));
        QCOMPARE(rows.first().statusText, QStringLiteral("无自报故障"));
        QCOMPARE(rows.at(1).detector, 7);
        QCOMPARE(rows.at(1).temperature, 26.0);
        QCOMPARE(rows.last().observedAt, base);
        QCOMPARE(rows.last().detector, 1);
        QCOMPARE(rows.last().temperature, 20.0);
        QCOMPARE(rows.last().co, 0.0);
        QTRY_COMPARE(table->model()->rowCount(), 480);
        QCOMPARE(table->model()->index(0, 2).data().toString(), QStringLiteral("27"));
        QCOMPARE(table->model()->index(0, 3).data().toString(), QStringLiteral("10"));
        QCOMPARE(table->model()->index(0, 4).data().toString(), QStringLiteral("7"));
        QCOMPARE(table->model()->index(0, 6).data().toString(), QStringLiteral("无自报故障"));
        QCOMPARE(table->model()->index(0, 0).data().toString(),
                 base.addSecs(59).toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
#endif
        // User-facing error string for invalid database path must be Chinese.
        QString badErr;
        History::LocalStore badStore(dir.path());
        QVERIFY(!badStore.isOpen());
        QVERIFY(badStore.openError().contains(QStringLiteral("无法")));
    }

    void manualClearRequiresConfirmationAndRefreshesPlot()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("local.sqlite");
        const auto csv = dir.filePath("saved.csv");
        const auto log = dir.filePath("data.log");
        QFile mcuLog(log);
        QVERIFY(mcuLog.open(QIODevice::WriteOnly));
        const QByteArray mcuBytes = "2026-02-04 13:01:02,-4,0,12,2,13,3,14,4,15,5,16,6,17,7,-32768,65535,-50\r\n";
        QCOMPARE(mcuLog.write(mcuBytes), qint64(mcuBytes.size()));
        mcuLog.close();
        HistoryWidget widget(nullptr, path);
        widget.resize(820, 610);
        widget.show();
        auto local = widget.findChild<QTabWidget *>()->widget(1);
        auto table = local->findChild<QTableView *>();
        auto plot = local->findChild<QWidget *>("historyLocalPlot");
        auto clear = local->findChild<QPushButton *>("clearLocalHistory");
        auto status = local->findChild<QLabel *>("localCleanupStatus");
        QVERIFY(table && plot && clear && status);
        QCoreApplication::processEvents();
        const auto empty = plot->grab().toImage();
        History::LocalSample sample;
        sample.detector = 1;
        sample.observedAt = QDateTime::currentDateTimeUtc();
        sample.temperature = 25;
        QVERIFY(widget.appendLocalSample(sample));
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QVERIFY(plot->grab().toImage() != empty);
        QString error;
        History::LocalStore reader(path);
        QVERIFY(reader.exportCsv(csv, error));
        QFile exported(csv);
        QVERIFY(exported.open(QIODevice::ReadOnly));
        const auto saved = exported.readAll();
        exported.close();
        QVERIFY(!saved.isEmpty());
        QVERIFY(chooseClear(clear, false));
        QCOMPARE(table->model()->rowCount(), 1);
        QCOMPARE(reader.recent(error).size(), 1);

        const auto connection = QStringLiteral("history-busy");
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery writer(db);
            for (const auto &lock : {QStringLiteral("BEGIN IMMEDIATE"), QStringLiteral("BEGIN EXCLUSIVE")}) {
                QVERIFY(writer.exec(lock));
                QElapsedTimer timer;
                timer.start();
                QVERIFY(chooseClear(clear, true));
                QVERIFY(status->text().contains(QStringLiteral("未清空")));
                QCOMPARE(table->model()->rowCount(), 1);
                const auto rows = reader.recent(error);
                if (lock.endsWith(QStringLiteral("EXCLUSIVE"))) {
                    QVERIFY(!error.isEmpty());
                    QVERIFY(rows.isEmpty());
                } else {
                    QCOMPARE(rows.size(), 1);
                }
                QVERIFY(timer.elapsed() < 2000);
                QVERIFY(writer.exec("ROLLBACK"));
            }
        }
        QSqlDatabase::removeDatabase(connection);

        QVERIFY(chooseClear(clear, true));
        QCOMPARE(table->model()->rowCount(), 0);
        QVERIFY(status->text().contains(QStringLiteral("已清空")));
        QVERIFY(reader.recent(error).isEmpty());
        QVERIFY(error.isEmpty());
        // Compare the empty plot independently of size changes caused by the status label.
        plot->setFixedSize(empty.size() / empty.devicePixelRatio());
        QCOMPARE(plot->grab().toImage(), empty);
        QVERIFY(mcuLog.open(QIODevice::ReadOnly));
        QCOMPARE(mcuLog.readAll(), mcuBytes);
        mcuLog.close();
        QCOMPARE(History::importMcuLogs({log}).records.size(), 1);
        QVERIFY(exported.open(QIODevice::ReadOnly));
        QCOMPARE(exported.readAll(), saved);
        QVERIFY(widget.appendLocalSample(sample));
        QTRY_COMPARE(table->model()->rowCount(), 1);
    }

    void automaticBusyRetryRemovesOldWarning()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("busy.sqlite");
        HistoryWidget widget(nullptr, path);
        auto timer = widget.findChild<QTimer *>("localCleanupTimer");
        auto status = widget.findChild<QLabel *>("localCleanupStatus");
        QVERIFY(timer && status);
        const auto connection = QStringLiteral("history-auto-busy");
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery lock(db);
            QVERIFY(lock.exec("BEGIN EXCLUSIVE"));
            timer->start(0);
            QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("未完成")), 1000);
            QVERIFY(lock.exec("ROLLBACK"));
            timer->start(0);
            QTRY_VERIFY_WITH_TIMEOUT(status->text().isEmpty() && status->isHidden(), 1000);
        }
        QSqlDatabase::removeDatabase(connection);
    }

    void refreshesAfterAnotherInstancePrunes()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("local.sqlite");
        History::LocalStore writer(path);
        History::LocalSample sample;
        sample.detector = 1;
        sample.observedAt = QDateTime::currentDateTimeUtc().addDays(-31);
        sample.temperature = 18;
        QString error;
        QVERIFY(writer.append(sample, error));
        HistoryWidget widget(nullptr, path);
        auto table = widget.findChild<QTabWidget *>()->widget(1)->findChild<QTableView *>();
        auto timer = widget.findChild<QTimer *>("localCleanupTimer");
        QVERIFY(table && timer);
        QCOMPARE(table->model()->rowCount(), 1);
        int removed = 0;
        QVERIFY(writer.pruneBatch(QDateTime::currentDateTimeUtc(), removed, error));
        QCOMPARE(removed, 1);
        timer->start(0); // This instance deletes nothing.
        QTRY_COMPARE(table->model()->rowCount(), 0);
    }

    void retriesReadAfterCommittedCleanup_data()
    {
        QTest::addColumn<bool>("manual");
        QTest::newRow("expiry") << false;
        QTest::newRow("manual") << true;
    }

    void retriesReadAfterCommittedCleanup()
    {
        QFETCH(bool, manual);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("local.sqlite");
        History::LocalStore writer(path);
        History::LocalSample sample;
        sample.detector = 1;
        sample.observedAt = QDateTime::currentDateTimeUtc().addDays(-31);
        sample.temperature = 7;
        QString error;
        QVERIFY(writer.append(sample, error));
        HistoryWidget widget(nullptr, path);
        auto table = widget.findChild<QTabWidget *>()->widget(1)->findChild<QTableView *>();
        auto timer = widget.findChild<QTimer *>("localCleanupTimer");
        auto clear = widget.findChild<QPushButton *>("clearLocalHistory");
        QVERIFY(table && timer && clear);
        QCOMPARE(table->model()->rowCount(), 1);
        const auto connection = QStringLiteral("history-transient-read");
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery fixture(db);
            // Make only the displayed column unreadable in this disposable DB.
            // The DELETE can commit normally; there is no race with a lock timer.
            QVERIFY(fixture.exec("ALTER TABLE sample_v1 RENAME COLUMN temperature TO unavailable"));
            if (manual)
                QVERIFY(chooseClear(clear, true));
            else
                timer->start(0);
            QTRY_COMPARE(table->model()->rowCount(), 0);
            QVERIFY(fixture.exec("SELECT COUNT(*) FROM sample_v1"));
            QVERIFY(fixture.next());
            QCOMPARE(fixture.value(0).toInt(), 0);
            fixture.finish();
            QVERIFY(fixture.exec("ALTER TABLE sample_v1 RENAME COLUMN unavailable TO temperature"));
        }
        QSqlDatabase::removeDatabase(connection);
        timer->stop(); // No new cleanup pass or sample in this widget.
        // A second deletion would remove this backdated sample, too.
        sample.temperature = 29;
        QVERIFY(writer.append(sample, error));
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QCOMPARE(table->model()->index(0, 2).data().toString(), QStringLiteral("29"));
    }

    void automaticallyPrunesWithoutNewSamples()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("local.sqlite");
        {
            History::LocalStore store(path);
            History::LocalSample sample;
            sample.detector = 1;
            sample.observedAt = QDateTime::currentDateTimeUtc().addDays(-31);
            sample.temperature = 9;
            QString error;
            QVERIFY(store.append(sample, error));
            sample.observedAt = QDateTime::currentDateTimeUtc();
            sample.temperature = 22;
            QVERIFY(store.append(sample, error));
        }
        HistoryWidget widget(nullptr, path);
        auto view = widget.findChild<QTabWidget *>()->widget(1)->findChild<QTableView *>();
        QCOMPARE(view->model()->rowCount(), 2);
        QTRY_COMPARE(view->model()->rowCount(), 1);
        QCOMPARE(view->model()->index(0, 2).data().toString(), QStringLiteral("22"));
        HistoryWidget reopened(nullptr, path);
        QCOMPARE(reopened.findChild<QTabWidget *>()->widget(1)->findChild<QTableView *>()->model()->rowCount(), 1);
    }

    void clearPausesWriterAndPreservesNewSamples()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("local.sqlite");
        const auto now = QDateTime::currentDateTimeUtc();
        {
            History::LocalStore seed(path);
            QVector<History::LocalSample> rows;
            rows.reserve(2 * History::ManualCleanupRows + 5);
            for (int i = 0; i < rows.capacity(); ++i) {
                History::LocalSample s;
                s.observedAt = now.addMSecs(i);
                s.detector = 1;
                s.temperature = 10 + (i % 30);
                rows.push_back(s);
            }
            QString error;
            QVERIFY2(seed.appendBatch(rows, error), qPrintable(error));
        }
        HistoryWidget widget(nullptr, path);
        auto *tabs = widget.findChild<QTabWidget *>();
        auto *table = tabs->widget(1)->findChild<QTableView *>();
        auto *clear = tabs->widget(1)->findChild<QPushButton *>("clearLocalHistory");
        auto *status = tabs->widget(1)->findChild<QLabel *>("localCleanupStatus");
        QVERIFY(table && clear && status);
        QCOMPARE(table->model()->rowCount(), History::LatestLocalRows);
        QVERIFY(chooseClear(clear, true));
        History::LocalSample fresh;
        fresh.observedAt = now.addSecs(1);
        fresh.detector = 2;
        fresh.temperature = 77;
        QVERIFY(widget.appendLocalSample(fresh));
        QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("已清空")), 5000);
        QVERIFY(status->text().contains(QStringLiteral("共删除 2053 行")));
        QTRY_COMPARE(table->model()->rowCount(), 1);
        History::LocalStore reader(path);
        QString error;
        const auto left = reader.recent(error);
        QVERIFY(error.isEmpty());
        QCOMPARE(left.size(), 1);
        QCOMPARE(left.first().detector, 2);
        QCOMPARE(left.first().temperature, 77.0);
        QCOMPARE(table->model()->index(0, 2).data().toString(), QStringLiteral("77"));
    }

    void writerRetriesBoundedAndKeepsLostRowWarning()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("writer-loss.sqlite");
        HistoryWidget widget(nullptr, path);
        widget.resize(820, 610);
        widget.show();
        auto *warning = widget.findChild<QLabel *>("historyRecordingStatus");
        QVERIFY(warning && warning->isHidden());
        QCOMPARE(widget.findChild<QTabWidget *>()->currentIndex(), 0);
        auto *table = widget.findChild<QTabWidget *>()->widget(1)->findChild<QTableView *>();
        QVERIFY(table);
        createTrigger(path, QStringLiteral("failhot"),
                      QStringLiteral("CREATE TRIGGER failhot BEFORE INSERT ON sample_v1"
                                     " WHEN NEW.temperature = 999"
                                     " BEGIN SELECT RAISE(ABORT, 'forced failure'); END"));
        History::LocalSample bad;
        bad.observedAt = QDateTime::currentDateTimeUtc();
        bad.detector = 1;
        bad.temperature = 999;
        QElapsedTimer retryTimer;
        retryTimer.start();
        QVERIFY(widget.appendLocalSample(bad));
        QTRY_VERIFY_WITH_TIMEOUT(warning->isVisible() && warning->text().contains(QStringLiteral("已累计丢失 1 行")), 4000);
        QCOMPARE(warning->property("tone").toString(), QStringLiteral("danger"));
        QVERIFY2(retryTimer.elapsed() < 4000, "retry loop was not bounded");
        History::LocalSample good;
        good.observedAt = bad.observedAt.addSecs(1);
        good.detector = 1;
        good.temperature = 25;
        QVERIFY(widget.appendLocalSample(good));
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QVERIFY(hasLabelContaining(widget, QStringLiteral("已累计丢失 1 行")));
        QVERIFY(hasLabelContaining(widget, QStringLiteral("后续记录仍在继续保存")));
        QVERIFY(warning->isVisible() && warning->text().contains(QStringLiteral("已恢复写入")));
        QCOMPARE(warning->property("tone").toString(), QStringLiteral("warning"));
        createTrigger(path, QStringLiteral("dropfail"), QStringLiteral("DROP TRIGGER failhot"));
        History::LocalSample good2 = good;
        good2.observedAt = good.observedAt.addSecs(1);
        good2.temperature = 26;
        QVERIFY(widget.appendLocalSample(good2));
        QTRY_COMPARE(table->model()->rowCount(), 2);
        QVERIFY(warning->isVisible() && warning->text().contains(QStringLiteral("已累计丢失 1 行")));
        QVERIFY(hasLabelContaining(widget, QStringLiteral("已累计丢失 1 行")));
        History::LocalStore reader(path);
        QString error;
        const auto rows = reader.recent(error);
        QVERIFY(error.isEmpty());
        QCOMPARE(rows.size(), 2);
        QVERIFY(std::none_of(rows.cbegin(), rows.cend(),
                             [](const auto &row) { return row.temperature == 999.0; }));
    }

    void destructorDrainsAndReleasesPausedWriter()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("local.sqlite");
        {
            History::LocalStore seed(path);
            QVector<History::LocalSample> rows;
            const auto now = QDateTime::currentDateTimeUtc();
            for (int i = 0; i < History::ManualCleanupRows + 6; ++i) {
                History::LocalSample s;
                s.observedAt = now.addMSecs(i);
                s.detector = 1;
                s.temperature = 12;
                rows.push_back(s);
            }
            QString error;
            QVERIFY2(seed.appendBatch(rows, error), qPrintable(error));
        }
        History::LocalSample fresh;
        fresh.observedAt = QDateTime::currentDateTimeUtc().addSecs(1);
        fresh.detector = 2;
        fresh.temperature = 88;
        {
            HistoryWidget widget(nullptr, path);
            auto *clear = widget.findChild<QPushButton *>("clearLocalHistory");
            QVERIFY(clear);
            QVERIFY(chooseClear(clear, true));
            QVERIFY(widget.appendLocalSample(fresh));
        }
        History::LocalStore reader(path);
        QString error;
        const auto rows = reader.recent(error);
        QVERIFY(error.isEmpty());
        QVERIFY(rows.size() >= 7);
        QVERIFY(std::any_of(rows.cbegin(), rows.cend(),
                            [](const auto &row) { return row.temperature == 88.0; }));
    }

    void exportWaitsForWritesQueuedDuringFilePicker()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("export.sqlite");
        const auto csv = dir.filePath("exported.csv");
        HistoryWidget widget(nullptr, path);
        auto *local = widget.findChild<QTabWidget *>()->widget(1);
        QPushButton *exportLocal = local->findChild<QPushButton *>(QStringLiteral("exportLocalHistory"));
        QVERIFY(exportLocal);
        History::LocalSample first;
        first.observedAt = QDateTime::currentDateTimeUtc();
        first.detector = 1;
        first.temperature = 21;
        QVERIFY(widget.appendLocalSample(first));
        QVERIFY(widget.flushPendingWrites(5000));
        bool picked = false;
        QTimer picker;
        picker.setInterval(10);
        QObject::connect(&picker, &QTimer::timeout, &widget, [&] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            History::LocalSample late;
            late.observedAt = first.observedAt.addSecs(1);
            late.detector = 2;
            late.temperature = 66;
            widget.appendLocalSample(late);
            dialog->setDirectory(dir.path());
            dialog->selectFile(QStringLiteral("exported.csv"));
            static_cast<QDialog *>(dialog)->accept();
            picked = true;
            picker.stop();
        });
        picker.start();
        exportLocal->click();
        QVERIFY(picked);
        QTRY_VERIFY(QFileInfo::exists(csv) && QFileInfo(csv).size() > 0);
        QFile file(csv);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        QVERIFY(bytes.contains("\"21\""));
        QVERIFY(bytes.contains("\"66\""));
        QVERIFY(bytes.contains("\"2\""));
    }

    void exportIsRejectedWhileManualClearIsRunning()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("local.sqlite");
        const auto now = QDateTime::currentDateTimeUtc();
        {
            History::LocalStore seed(path);
            QVector<History::LocalSample> rows;
            rows.reserve(History::ManualCleanupRows + 5);
            for (int i = 0; i < rows.capacity(); ++i) {
                History::LocalSample s;
                s.observedAt = now.addMSecs(i);
                s.detector = 1;
                s.temperature = 11;
                rows.push_back(s);
            }
            QString error;
            QVERIFY2(seed.appendBatch(rows, error), qPrintable(error));
        }
        HistoryWidget widget(nullptr, path);
        auto *local = widget.findChild<QTabWidget *>()->widget(1);
        auto *clear = local->findChild<QPushButton *>("clearLocalHistory");
        QPushButton *exportLocal = local->findChild<QPushButton *>(QStringLiteral("exportLocalHistory"));
        QVERIFY(clear && exportLocal);
        QVERIFY(chooseClear(clear, true));
        bool warningSeen = false;
        QTimer::singleShot(0, &widget, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                warningSeen = box->windowTitle().contains(QStringLiteral("导出失败"))
                           && box->text().contains(QStringLiteral("正在清空本机历史"));
                box->accept();
            }
        });
        exportLocal->click();
        QVERIFY(warningSeen);
        auto *status = local->findChild<QLabel *>("localCleanupStatus");
        QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("已清空")), 5000);
    }

    void detectorGapWaitsForDataCommit()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("gap-commit.sqlite");
        HistoryWidget widget(nullptr, path);
        using namespace DetectorTelemetry;
        auto makeSnap = [](const QDateTime &at, qint16 temperature) {
            Snapshot snap;
            snap.receivedUtc = at;
            snap.detectorCount = 1;
            snap.detectors[0] = {LinkState::Online, true, temperature, 10, 5, 0};
            return snap;
        };
        const auto base = QDateTime::currentDateTimeUtc();
        createTrigger(path, QStringLiteral("gapfail"),
                      QStringLiteral("CREATE TRIGGER gapfail BEFORE INSERT ON sample_v1"
                                     " WHEN NEW.detector = 1 AND NEW.temperature = 25"
                                     " BEGIN SELECT RAISE(ABORT, 'forced failure'); END"));
        widget.recordDetectorSnapshot(makeSnap(base, 25));
        widget.recordDetectorGap(base.addSecs(1));
        QTRY_VERIFY_WITH_TIMEOUT(hasLabelContaining(widget, QStringLiteral("已累计丢失 1 行")), 4000);
        {
            History::LocalStore reader(path);
            QString error;
            const auto rows = reader.recent(error);
            QVERIFY(error.isEmpty());
            QVERIFY2(rows.isEmpty(), "gap marker must not persist when its data batch fails");
        }
        createTrigger(path, QStringLiteral("gapdrop"), QStringLiteral("DROP TRIGGER gapfail"));
        const auto second = base.addSecs(2);
        const auto gapAt = base.addSecs(3);
        widget.recordDetectorSnapshot(makeSnap(second, 26));
        widget.recordDetectorGap(gapAt);
        QVERIFY(widget.flushPendingWrites(5000));
        History::LocalStore reader(path);
        QString error;
        const auto rows = reader.recent(error);
        QVERIFY(error.isEmpty());
        QCOMPARE(rows.size(), 2);
        QVERIFY(rows.at(0).streamGap);
        QCOMPARE(rows.at(0).observedAt, gapAt);
        QVERIFY(rows.at(0).statusText.contains(QStringLiteral("采样流中断")));
        QCOMPARE(rows.at(1).detector, 1);
        QCOMPARE(rows.at(1).temperature, 26.0);
        QCOMPARE(rows.at(1).observedAt, second);
        QVERIFY(hasLabelContaining(widget, QStringLiteral("已累计丢失 1 行")));
    }

    void flushTimeoutReturnsFalseWhileWriterIsBusy()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("flush-timeout.sqlite");
        HistoryWidget widget(nullptr, path);
        createTrigger(path, QStringLiteral("flushfail"),
                      QStringLiteral("CREATE TRIGGER flushfail BEFORE INSERT ON sample_v1"
                                     " WHEN NEW.temperature = 999"
                                     " BEGIN SELECT RAISE(ABORT, 'forced failure'); END"));
        History::LocalSample bad;
        bad.observedAt = QDateTime::currentDateTimeUtc();
        bad.detector = 1;
        bad.temperature = 999;
        QVERIFY(widget.appendLocalSample(bad));
        QVERIFY(!widget.flushPendingWrites(20));
        QTRY_VERIFY_WITH_TIMEOUT(hasLabelContaining(widget, QStringLiteral("已累计丢失 1 行")), 4000);
        createTrigger(path, QStringLiteral("flushdrop"), QStringLiteral("DROP TRIGGER flushfail"));
        History::LocalSample good;
        good.observedAt = bad.observedAt.addSecs(1);
        good.detector = 1;
        good.temperature = 25;
        QVERIFY(widget.appendLocalSample(good));
        QVERIFY(widget.flushPendingWrites(5000));
        History::LocalStore reader(path);
        QString error;
        const auto rows = reader.recent(error);
        QVERIFY(error.isEmpty());
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().temperature, 25.0);
    }

    void multiRowSnapshotBatchIsAtomicAndCountsAllLostRows()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("multi-row-loss.sqlite");
        HistoryWidget widget(nullptr, path);
        auto *table = widget.findChild<QTabWidget *>()->widget(1)->findChild<QTableView *>();
        QVERIFY(table);
        using namespace DetectorTelemetry;
        auto makeSnapshot = [](const QDateTime &at, qint16 temperature) {
            Snapshot snap;
            snap.receivedUtc = at;
            snap.detectorCount = 8;
            for (int d = 0; d < 8; ++d)
                snap.detectors[static_cast<size_t>(d)] = {
                    LinkState::Online, true, static_cast<qint16>(temperature + d), 10,
                    static_cast<quint16>(d), 0};
            return snap;
        };
        createTrigger(path, QStringLiteral("midrow"),
                      QStringLiteral("CREATE TRIGGER midrow BEFORE INSERT ON sample_v1"
                                     " WHEN NEW.detector = 5"
                                     " BEGIN SELECT RAISE(ABORT, 'forced failure'); END"));
        const auto base = QDateTime::currentDateTimeUtc();
        widget.recordDetectorSnapshot(makeSnapshot(base, 35));
        QTRY_VERIFY_WITH_TIMEOUT(hasLabelContaining(widget, QStringLiteral("已累计丢失 8 行")), 4000);
        {
            History::LocalStore reader(path);
            QString error;
            const auto rows = reader.recent(error);
            QVERIFY(error.isEmpty());
            QVERIFY2(rows.isEmpty(), "a failed multi-row snapshot batch must roll back completely");
        }
        QCOMPARE(table->model()->rowCount(), 0);
        createTrigger(path, QStringLiteral("midrowdrop"), QStringLiteral("DROP TRIGGER midrow"));
        widget.recordDetectorSnapshot(makeSnapshot(base.addSecs(1), 36));
        QTRY_COMPARE(table->model()->rowCount(), 8);
        History::LocalStore reader(path);
        QString error;
        const auto rows = reader.recent(error);
        QVERIFY(error.isEmpty());
        QCOMPARE(rows.size(), 8);
        for (const auto &row : rows)
            QVERIFY(row.temperature.value_or(-1) >= 36.0 && row.temperature.value_or(-1) < 44.0);
        QVERIFY(hasLabelContaining(widget, QStringLiteral("已累计丢失 8 行")));
    }

    void mergedSnapshotsResolveDeferredGapWithFirstTimestamp()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("local.sqlite");
        const auto now = QDateTime::currentDateTimeUtc();
        {
            History::LocalStore seed(path);
            QVector<History::LocalSample> rows;
            rows.reserve(History::ManualCleanupRows + 5);
            for (int i = 0; i < rows.capacity(); ++i) {
                History::LocalSample s;
                s.observedAt = now.addMSecs(i);
                s.detector = 1;
                s.temperature = 11;
                rows.push_back(s);
            }
            QString error;
            QVERIFY2(seed.appendBatch(rows, error), qPrintable(error));
        }
        HistoryWidget widget(nullptr, path);
        auto *local = widget.findChild<QTabWidget *>()->widget(1);
        auto *clear = local->findChild<QPushButton *>("clearLocalHistory");
        auto *status = local->findChild<QLabel *>("localCleanupStatus");
        QVERIFY(clear && status);
        QVERIFY(chooseClear(clear, true)); // pauses writer after first clear batch
        using namespace DetectorTelemetry;
        auto makeSnap = [&](const QDateTime &at, qint16 temperature) {
            Snapshot snap;
            snap.receivedUtc = at;
            snap.detectorCount = 1;
            snap.detectors[0] = {LinkState::Online, true, temperature, 10, 5, 0};
            return snap;
        };
        const auto t1 = now.addSecs(1);
        const auto t2 = now.addSecs(2);
        const auto gapAt1 = now.addSecs(10);
        const auto gapAt2 = now.addSecs(11);
        widget.recordDetectorSnapshot(makeSnap(t1, 21));
        widget.recordDetectorGap(gapAt1);
        widget.recordDetectorSnapshot(makeSnap(t2, 22));
        widget.recordDetectorGap(gapAt2);
        QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("已清空")), 5000);
        QVERIFY(widget.flushPendingWrites(5000));
        History::LocalStore reader(path);
        QString error;
        const auto rows = reader.recent(error);
        QVERIFY(error.isEmpty());
        QCOMPARE(rows.size(), 3);
        QVERIFY(rows.at(0).streamGap);
        QCOMPARE(rows.at(0).observedAt, gapAt1);
        QCOMPARE(rows.at(1).detector, 1);
        QCOMPARE(rows.at(1).observedAt, t2);
        QCOMPARE(rows.at(1).temperature, 22.0);
        QCOMPARE(rows.at(2).detector, 1);
        QCOMPARE(rows.at(2).observedAt, t1);
        QCOMPARE(rows.at(2).temperature, 21.0);
    }

    void sourcesAreSeparate()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto databasePath = dir.filePath(QStringLiteral("history-test.sqlite"));
        HistoryWidget widget(nullptr, databasePath);
        const auto tabs = widget.findChild<QTabWidget *>();
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 3);
        QCOMPARE(tabs->tabText(0), QString::fromUtf8("实时曲线"));
        QCOMPARE(tabs->tabText(1), QString::fromUtf8("本机历史"));
        QCOMPARE(tabs->tabText(2), QString::fromUtf8("MCU 日志"));
        auto live = tabs->widget(0);
        auto local = tabs->widget(1)->findChild<QTableView *>();
        auto mcu = tabs->widget(2)->findChild<QTableView *>();
        QVERIFY(live && local && mcu);
        QVERIFY(live->findChild<QComboBox *>("modbusTrendDetector"));
        QVERIFY(live->findChild<QComboBox *>("modbusTrendField"));
        QVERIFY(live->findChild<QWidget *>("modbusTrendPlot"));
        QCOMPARE(local->model()->rowCount(), 0); // No synthetic signal has been injected yet.
        QCOMPARE(mcu->model()->rowCount(), 0);
        QCOMPARE(local->model()->columnCount(), 7);
        QCOMPARE(mcu->model()->columnCount(), 20);
        const auto localMetric = local->parentWidget()->findChild<QComboBox *>("historyLocalField");
        const auto mcuMetric = mcu->parentWidget()->findChild<QComboBox *>("historyMcuField");
        QVERIFY(localMetric && mcuMetric);
        QCOMPARE(localMetric->itemData(2).toInt(), int(History::PlotField::Co));
        QCOMPARE(mcuMetric->itemData(2).toInt(), int(History::PlotField::BmsTemperature));
        QVERIFY(mcu->parentWidget()->findChild<QWidget *>("historyMcuPlot"));
        QVERIFY(local->parentWidget()->findChild<QWidget *>("historyLocalPlot"));
#if __has_include("detectortelemetry.h")
        using namespace DetectorTelemetry;
        Snapshot snap;
        snap.receivedUtc = QDateTime::currentDateTimeUtc();
        snap.detectorCount = 4;
        snap.detectors[0] = {LinkState::Online, true, -5, 123, 0, 0x02}; // smoke faulty
        snap.detectors[1] = {LinkState::Offline, false, 888, 888, 888, 0};
        snap.detectors[2] = {LinkState::Masked, false, 999, 999, 999, 0};
        snap.detectors[3] = {LinkState::Online, false, 777, 777, 777, 0};
        widget.recordDetectorGap(snap.receivedUtc); // no recorded stream yet
        widget.recordDetectorSnapshot(snap);
        QTRY_COMPARE(local->model()->rowCount(), 1);
        QVERIFY(local->model()->headerData(0, Qt::Horizontal).toString().contains(QStringLiteral("本地时间")));
        QCOMPARE(local->model()->headerData(2, Qt::Horizontal).toString(), QStringLiteral("温度 (℃)"));
        QCOMPARE(local->model()->index(0, 0).data().toString(),
                 snap.receivedUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
        QCOMPARE(local->model()->index(0, 1).data().toString(), QString("1"));
        QCOMPARE(local->model()->index(0, 2).data().toString(), QString("-5"));
        QVERIFY(local->model()->index(0, 3).data().toString().isEmpty());
        QCOMPARE(local->model()->index(0, 4).data().toString(), QString("0"));
        QCOMPARE(local->model()->index(0, 5).data().toString(), QString("2"));

        widget.recordDetectorGap(snap.receivedUtc.addSecs(1));
        widget.recordDetectorGap(snap.receivedUtc.addSecs(2)); // duplicate ignored
        snap.receivedUtc = snap.receivedUtc.addSecs(3);
        snap.detectors[0].faultBits = 0;
        widget.recordDetectorSnapshot(snap);
        QTRY_COMPARE(local->model()->rowCount(), 3);
        QCOMPARE(local->model()->index(0, 5).data().toString(), QString("0"));
        QCOMPARE(local->model()->index(0, 3).data().toString(), QString("123"));
        for (int col = 1; col < 6; ++col)
            QVERIFY(local->model()->index(1, col).data().toString().isEmpty());
        QVERIFY(local->model()->index(1, 6).data().toString().contains(QStringLiteral("本机标记")));
        HistoryWidget reopened(nullptr, databasePath);
        const auto restored = reopened.findChild<QTabWidget *>()->widget(1)->findChild<QTableView *>();
        QCOMPARE(restored->model()->rowCount(), 3);
        QVERIFY(restored->model()->index(1, 1).data().toString().isEmpty());
#else
        History::LocalSample sample;
        sample.observedAt = QDateTime::currentDateTimeUtc();
        sample.detector = 1;
        sample.co = 0;
        QVERIFY(widget.appendLocalSample(sample));
        QTRY_COMPARE(local->model()->rowCount(), 1);
        QCOMPARE(local->model()->index(0, 4).data().toString(), QString("0"));
#endif
        QCOMPARE(mcu->model()->rowCount(), 0);
    }

    void liveCurveAndMultiDetectorMcuLogs()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto databasePath = dir.filePath(QStringLiteral("curves.sqlite"));
        const auto logPath = dir.filePath(QStringLiteral("data.log"));
        QFile logFile(logPath);
        QVERIFY(logFile.open(QIODevice::WriteOnly));
        logFile.write("2026-02-04 13:01:00,20,10,30,20,40,30,50,40,60,50,70,60,80,70,90,80,25\r\n");
        logFile.write("2026-02-04 13:01:05,22,12,35,24,43,32,55,44,62,52,75,64,82,72,95,84,28\r\n");
        logFile.close();

        const auto imported = History::importMcuLogs({logPath});
        QCOMPARE(imported.records.size(), 2);
        const auto det1Temp = History::plotMcu(imported.records, 1, History::PlotField::Temperature);
        const auto det2Temp = History::plotMcu(imported.records, 2, History::PlotField::Temperature);
        const auto det5Smoke = History::plotMcu(imported.records, 5, History::PlotField::Smoke);
        const auto bmsTemp = History::plotMcu(imported.records, 1, History::PlotField::BmsTemperature);
        QCOMPARE(det1Temp.size(), 1);
        QCOMPARE(det1Temp.at(0).at(0).value, 20.0);
        QCOMPARE(det2Temp.at(0).at(0).value, 30.0);
        QCOMPARE(det5Smoke.at(0).at(1).value, 52.0);
        QCOMPARE(bmsTemp.at(0).at(1).value, 28.0);

        HistoryWidget widget(nullptr, databasePath);
        widget.resize(820, 610);
        widget.show();
        auto *tabs = widget.findChild<QTabWidget *>();
        QVERIFY(tabs);
        tabs->setCurrentIndex(0);
        auto *detector = tabs->widget(0)->findChild<QComboBox *>("modbusTrendDetector");
        auto *field = tabs->widget(0)->findChild<QComboBox *>("modbusTrendField");
        auto *plot = tabs->widget(0)->findChild<QWidget *>("modbusTrendPlot");
        QVERIFY(detector && field && plot);
        auto *localPlot = widget.findChild<QWidget *>("historyLocalPlot");
        auto *mcuPlot = widget.findChild<QWidget *>("historyMcuPlot");
        QVERIFY(localPlot && mcuPlot);
        QVERIFY(localPlot->accessibleName().contains(QStringLiteral("℃")));
        QVERIFY(mcuPlot->accessibleName().contains(QStringLiteral("MCU 时间（无时区）")));
        const auto emptyImg = plot->grab().toImage();
#if __has_include("detectortelemetry.h")
        using namespace DetectorTelemetry;
        const auto base = QDateTime::currentDateTimeUtc();
        for (int s = 0; s < 3; ++s) {
            Snapshot snap;
            snap.receivedUtc = base.addSecs(s);
            snap.detectorCount = 8;
            for (int d = 0; d < 8; ++d) {
                const qint16 temp = (d % 2 == 0)
                    ? static_cast<qint16>(20 + d * 5 + s)
                    : static_cast<qint16>(60 - s * 4);
                snap.detectors[static_cast<size_t>(d)] = {
                    LinkState::Online, true, temp, quint16(10 + d * 3), static_cast<quint16>(d), 0};
            }
            widget.recordDetectorSnapshot(snap);
        }
        widget.recordDetectorGap(base.addSecs(4));
        const auto det0Img = plot->grab().toImage();
        QVERIFY(det0Img != emptyImg);
        detector->setCurrentIndex(1);
        const auto det1Img = plot->grab().toImage();
        QVERIFY(det1Img != det0Img);

        DetectorReadoutStyle::Units units{};
        units[DetectorReadoutStyle::Temperature] = {1, QString()};
        units[DetectorReadoutStyle::Smoke] = {3, QString()};
        units[DetectorReadoutStyle::Co] = {3, QStringLiteral("自定义CO")};
        widget.setReadoutUnits(units);
        // No event loop or table reset between relabelling and checking the caption.
        QVERIFY(localPlot->accessibleName().contains(QStringLiteral("摄氏度")));
        QCOMPARE(field->itemData(3).toInt(), int(Field::Fault));
        QVERIFY(field->itemText(field->findData(int(Field::Temperature))).contains(QStringLiteral("摄氏度")));
        QVERIFY(field->itemText(field->findData(int(Field::Smoke))).contains(QStringLiteral("%")));
        QVERIFY(field->itemText(field->findData(int(Field::Co))).contains(QStringLiteral("自定义CO")));
#endif
    }
};

QTEST_MAIN(HistoryWidgetTest)
#include "history_widget_test.moc"
