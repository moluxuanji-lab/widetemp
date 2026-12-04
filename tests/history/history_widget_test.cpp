#include "historywidget.h"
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
        QCOMPARE(local->model()->rowCount(), 0); // There is no live producer in this draft.
        QCOMPARE(mcu->model()->rowCount(), 0);
        QCOMPARE(local->model()->columnCount(), 7);
        QCOMPARE(mcu->model()->columnCount(), 20);
        History::LocalSample sample;
        sample.observedAt = QDateTime::currentDateTimeUtc();
        sample.detector = 1;
        sample.co = 0;
        QVERIFY(widget.appendLocalSample(sample)); // synthetic accepted record, not device data
        QTRY_COMPARE(local->model()->rowCount(), 1);
        QCOMPARE(local->model()->index(0, 4).data().toString(), QString("0"));
        QVERIFY(local->model()->index(0, 3).data().toString().isEmpty());
        QCOMPARE(mcu->model()->rowCount(), 0);
    }
};

QTEST_MAIN(HistoryWidgetTest)
#include "history_widget_test.moc"
