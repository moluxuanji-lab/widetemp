#include "historywidget.h"
#if __has_include("detectortelemetry.h")
#include "detectortelemetry.h"
#endif
#include <QComboBox>
#include <QHeaderView>
#include <QMessageBox>
#include <QPushButton>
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
private slots:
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
        QVERIFY(tabs && tabs->widget(1)->isEnabled());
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
        auto local = widget.findChild<QTabWidget *>()->widget(0);
        auto table = local->findChild<QTableView *>();
        QVERIFY(table);
        QCOMPARE(table->horizontalHeader()->sectionResizeMode(6), QHeaderView::Stretch);
        for (auto *lbl : widget.findChildren<QLabel *>())
            QVERIFY(!lbl->text().contains(QStringLiteral("卡片")));

#if __has_include("detectortelemetry.h")
        using namespace DetectorTelemetry;
        QElapsedTimer elapsed;
        elapsed.start();
        const auto base = QDateTime::currentDateTimeUtc().addSecs(-120);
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
        // Enqueue must stay lightweight on the GUI thread.
        QVERIFY(elapsed.elapsed() < 2000);
        QVERIFY(widget.flushPendingWrites(5000));
        History::LocalStore reader(path);
        QString error;
        const auto rows = reader.recent(error);
        QVERIFY(error.isEmpty());
        QCOMPARE(rows.size(), 480);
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
        auto local = widget.findChild<QTabWidget *>()->widget(0);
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
        auto table = widget.findChild<QTabWidget *>()->widget(0)->findChild<QTableView *>();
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
        auto table = widget.findChild<QTabWidget *>()->widget(0)->findChild<QTableView *>();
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
        auto view = widget.findChild<QTabWidget *>()->widget(0)->findChild<QTableView *>();
        QCOMPARE(view->model()->rowCount(), 2);
        QTRY_COMPARE(view->model()->rowCount(), 1);
        QCOMPARE(view->model()->index(0, 2).data().toString(), QStringLiteral("22"));
        HistoryWidget reopened(nullptr, path);
        QCOMPARE(reopened.findChild<QTabWidget *>()->widget(0)->findChild<QTableView *>()->model()->rowCount(), 1);
    }

    void sourcesAreSeparate()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto databasePath = dir.filePath(QStringLiteral("history-test.sqlite"));
        HistoryWidget widget(nullptr, databasePath);
        const auto tabs = widget.findChild<QTabWidget *>();
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->tabText(0), QString::fromUtf8("本机历史"));
        QCOMPARE(tabs->tabText(1), QString::fromUtf8("MCU 日志"));
        auto local = tabs->widget(0)->findChild<QTableView *>();
        auto mcu = tabs->widget(1)->findChild<QTableView *>();
        QVERIFY(local && mcu);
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
        const auto restored = reopened.findChild<QTabWidget *>()->widget(0)->findChild<QTableView *>();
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
};

QTEST_MAIN(HistoryWidgetTest)
#include "history_widget_test.moc"
