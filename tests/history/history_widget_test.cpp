#include "historywidget.h"
#if __has_include("detectortelemetry.h")
#include "detectortelemetry.h"
#endif
#include <QComboBox>
#include <QLabel>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QtTest>

class HistoryWidgetTest : public QObject {
    Q_OBJECT
private slots:
    void sourcesAreSeparate()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
#ifndef Q_OS_WIN
        qputenv("XDG_DATA_HOME", dir.path().toUtf8());
#else
        QSKIP("This isolated app-data test currently uses the Linux XDG_DATA_HOME override.");
#endif
        HistoryWidget widget;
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
        HistoryWidget reopened;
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
