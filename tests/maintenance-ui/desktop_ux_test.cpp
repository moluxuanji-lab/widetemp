// SPDX-License-Identifier: GPL-3.0-or-later
#include "cansender.h"
#include "cangateway.h"
#include "cansenderwidget.h"
#include "configmanager.h"
#include "../can/fakedriver.h"
#include "fluentmotion.h"
#include "fluentui.h"

#include "qtlocalization.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QLabel>
#include <QLibraryInfo>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QScopeGuard>
#include <QSpinBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include <QTranslator>
#include <QUdpSocket>
#include <QtTest>
#include <cmath>

class DesktopUxTest : public QObject
{
    Q_OBJECT

private slots:
    void fluentHierarchyAndSpinBoxArrows()
    {
        QWidget host;
        auto *cardLbl = FluentUI::title(QStringLiteral("卡片标题"), "card", &host);
        auto *sectionLbl = FluentUI::title(QStringLiteral("小节标题"), "section", &host);
        QVERIFY(cardLbl->font().pointSizeF() > sectionLbl->font().pointSizeF()
                || cardLbl->font().pixelSize() > sectionLbl->font().pixelSize());
        QCOMPARE(cardLbl->font().weight(), QFont::DemiBold);
        QCOMPARE(sectionLbl->font().weight(), QFont::DemiBold);
        QVERIFY(!cardLbl->font().family().isEmpty());
        QVERIFY(QFontMetrics(cardLbl->font()).height() > 0);
        QVERIFY(QFontMetrics(sectionLbl->font()).height() > 0);
        QVERIFY(QFontMetrics(cardLbl->font()).horizontalAdvance(cardLbl->text()) > 0);

        qApp->setStyle(new FluentUI::WidgetStyle);
        FluentUI::applyTheme(false);
        const QString light = qApp->styleSheet();
        FluentUI::applyTheme(true);
        const QString dark = qApp->styleSheet();
        for (const QString &qss : {light, dark}) {
            QVERIFY(qss.contains(QStringLiteral("QSpinBox")));
            QVERIFY(qss.contains(QStringLiteral("padding:4px 24px 4px 6px")));
            QVERIFY(qss.contains(QStringLiteral("arrow-up-")));
            QVERIFY(qss.contains(QStringLiteral("arrow-")));
        }
        // Verify the spin arrow resource paints neutral ink pixels at rest in light theme.
        FluentUI::applyTheme(false);
        QWidget spinHost;
        spinHost.resize(160, 56);
        auto *spin = new QSpinBox(&spinHost);
        spin->setRange(0, 100);
        spin->setGeometry(20, 10, 120, 36);
        spinHost.show();
        QVERIFY(QTest::qWaitForWindowExposed(&spinHost));
        const QImage spinPixels = spin->grab().toImage();
        bool arrowPainted = false;
        for (int y = 2; y < qMin(18, spinPixels.height()) && !arrowPainted; ++y) {
            for (int x = spinPixels.width() - 24; x < spinPixels.width() - 2; ++x) {
                const QColor c = spinPixels.pixelColor(x, y);
                if (qAbs(c.red() - 0x20) <= 6 && qAbs(c.green() - 0x20) <= 6
                    && qAbs(c.blue() - 0x20) <= 6) {
                    arrowPainted = true;
                    break;
                }
            }
        }
        QVERIFY2(arrowPainted, "spin arrow neutral glyph was not painted");
        qApp->setStyleSheet(QString());
    }

    void disabledMotionSwitchesImmediately()
    {
        class StaticStyle final : public QProxyStyle
        {
        public:
            int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                          QStyleHintReturn *data) const override
            {
                return hint == SH_Widget_Animate ? 0 : QProxyStyle::styleHint(hint, option, widget, data);
            }
        } style;
        QStackedWidget stack;
        stack.setStyle(&style);
        stack.addWidget(new QWidget);
        auto *target = new QWidget;
        stack.addWidget(target);
        stack.show();
        QVERIFY(QTest::qWaitForWindowExposed(&stack));
        QVERIFY(FluentMotion::reducedMotion(&stack));
        FluentMotion::transitionStack(&stack, target, FluentMotion::TransitionKind::Enter);
        QCOMPARE(stack.currentWidget(), target);
        QCOMPARE(target->x(), 0);
        QVERIFY(!stack.findChild<QWidget *>("fluentTransitionOverlay"));
        QVERIFY(FluentMotion::captureBeforeFade(&stack).isNull());
    }

    void controlContrastStatesAndMotionCurves()
    {
        const auto lum = [](const QColor &c) {
            const auto lin = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
            return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
        };
        const auto cr = [&lum](const QColor &a, const QColor &b) {
            const double la = lum(a), lb = lum(b);
            return (qMax(la, lb) + 0.05) / (qMin(la, lb) + 0.05);
        };
        qApp->setStyle(new FluentUI::WidgetStyle);
        for (bool dark : {false, true}) {
            FluentUI::applyTheme(dark);
            QWidget host;
            host.resize(260, 120);
            auto *unchecked = new QRadioButton(QStringLiteral("未选"), &host);
            unchecked->setGeometry(10, 10, 100, 28);
            unchecked->setChecked(false);
            unchecked->setEnabled(false);
            auto *checked = new QRadioButton(QStringLiteral("已选"), &host);
            checked->setGeometry(120, 10, 100, 28);
            checked->setChecked(true);
            checked->setEnabled(false);
            auto *bar = new QProgressBar(&host);
            bar->setGeometry(10, 50, 200, 20);
            bar->setRange(0, 100);
            bar->setValue(50);
            bar->setTextVisible(false);
            host.show();
            QVERIFY(QTest::qWaitForWindowExposed(&host));
            const qreal dpr = bar->devicePixelRatioF();
            const QRect indicator(0, 0, qRound(24 * dpr), qRound(28 * dpr));
            const QImage imgUnchecked = unchecked->grab().toImage().copy(indicator);
            const QImage imgChecked = checked->grab().toImage().copy(indicator);
            QVERIFY2(imgUnchecked != imgChecked, "disabled radio buttons lost checked vs unchecked difference");

            const QImage barImg = bar->grab().toImage();
            const QColor chunkColor = barImg.pixelColor(qRound(30 * dpr), qRound(10 * dpr));
            const QColor trackColor = barImg.pixelColor(qRound(170 * dpr), qRound(10 * dpr));
            QVERIFY2(cr(chunkColor, trackColor) >= 3.0,
                     qPrintable(QStringLiteral("progressbar chunk %1 vs track %2 contrast %3")
                                    .arg(chunkColor.name(), trackColor.name())
                                    .arg(cr(chunkColor, trackColor))));

            auto *textBar = new QProgressBar(&host);
            textBar->setGeometry(10, 82, 200, 22);
            textBar->setRange(0, 100);
            textBar->setValue(100);
            textBar->setTextVisible(true);
            textBar->show();
            QCoreApplication::processEvents();
            const QImage textBarImg = textBar->grab().toImage();
            const QColor accentColor = qApp->palette().color(QPalette::Highlight);
            const QColor bgColor = textBarImg.pixelColor(textBarImg.width() - 1, 0);
            const QColor fgColor = qApp->palette().color(QPalette::WindowText);
            bool foundTextInk = false;
            bool foundAccentInMargin = false;
            for (int y = 0; y < textBarImg.height(); ++y) {
                for (int x = qRound((textBar->width() - 38) * dpr); x < textBarImg.width(); ++x) {
                    const QColor c = textBarImg.pixelColor(x, y);
                    if (qAbs(c.red() - accentColor.red()) < 8
                        && qAbs(c.green() - accentColor.green()) < 8
                        && qAbs(c.blue() - accentColor.blue()) < 8)
                        foundAccentInMargin = true;
                    if (cr(c, bgColor) >= 4.5)
                        foundTextInk = true;
                }
            }
            QVERIFY2(!foundAccentInMargin, "progressbar chunk bled into right text margin");
            QVERIFY2(foundTextInk,
                     qPrintable(QStringLiteral("progressbar textVisible=true dark=%1 had no >=4.5:1 text ink in margin (fg=%2 bg=%3)")
                                    .arg(dark).arg(fgColor.name(), bgColor.name())));
        }

        // Checked + disabled temperature preset must not stay active accent blue.
        FluentUI::applyTheme(false);
        cansenderwidget sender;
        sender.resize(340, 420);
        sender.show();
        QVERIFY(QTest::qWaitForWindowExposed(&sender));
        auto *preset0 = sender.findChild<QPushButton *>(QStringLiteral("temperatureLevel0"));
        auto *preset1 = sender.findChild<QPushButton *>(QStringLiteral("temperatureLevel1"));
        auto *startBtn = sender.findChild<QPushButton *>(QStringLiteral("btnStartSend"));
        auto *stopBtn = sender.findChild<QPushButton *>(QStringLiteral("btnstopsend"));
        QVERIFY(preset0 && preset1 && startBtn && stopBtn);
        QTRY_VERIFY(preset1->y() > preset0->geometry().bottom());
        QTRY_VERIFY(stopBtn->y() > startBtn->geometry().bottom());
        QVERIFY(preset0->isChecked());
        preset0->setEnabled(false);
        QCoreApplication::processEvents();
        const QImage presetImg = preset0->grab().toImage();
        const QColor borderPx = presetImg.pixelColor(qRound(2 * presetImg.devicePixelRatio()), presetImg.height() / 2);
        QVERIFY(borderPx != QColor("#005fb8"));
        QVERIFY(borderPx != QColor("#dcebfc"));

        // Verify motion curves are bounded and monotonically increasing on [0, 1].
        for (const auto &curve : {FluentMotion::easeOut(), FluentMotion::drawerEase()}) {
            qreal prev = -1.0;
            for (int i = 0; i <= 10; ++i) {
                const qreal v = curve.valueForProgress(i / 10.0);
                QVERIFY(v >= -0.001 && v <= 1.001);
                QVERIFY(v >= prev - 0.001);
                prev = v;
            }
            QVERIFY(qAbs(curve.valueForProgress(0.0)) < 0.01);
            QVERIFY(qAbs(curve.valueForProgress(1.0) - 1.0) < 0.01);
        }
        qApp->setStyleSheet(QString());
    }

    void qtChineseTranslationsLoadFromAppDirectoryAndFallback()
    {
        const QString sourceDir = QLibraryInfo::path(QLibraryInfo::TranslationsPath);
        const QString catalog = QDir(sourceDir).filePath(QStringLiteral("qtbase_zh_CN.qm"));
        QVERIFY2(QFileInfo::exists(catalog), qPrintable(catalog));
        QTemporaryDir appDir;
        QVERIFY(appDir.isValid());
        QVERIFY(QDir().mkpath(QDir(appDir.path()).filePath(QStringLiteral("translations"))));
        QVERIFY(QFile::copy(catalog, QDir(appDir.path()).filePath(
                                        QStringLiteral("translations/qtbase_zh_CN.qm"))));
        const QStringList paths = WidetempLocalization::qtTranslationSearchPaths(appDir.path());
        QCOMPARE(paths.value(0), QDir(appDir.path()).filePath(QStringLiteral("translations")));
        QCOMPARE(paths.value(1), sourceDir);
        QTranslator translator;
        QVERIFY(WidetempLocalization::installQtChineseTranslations(*qApp, translator, paths));
        QCOMPARE(QCoreApplication::translate("QPlatformTheme", "OK"), QString::fromUtf8("确定"));
        QCoreApplication::removeTranslator(&translator);

        QTemporaryDir emptyAppDir;
        QVERIFY(emptyAppDir.isValid());
        QTranslator fallback;
        QVERIFY(WidetempLocalization::installQtChineseTranslations(
            *qApp, fallback,
            WidetempLocalization::qtTranslationSearchPaths(emptyAppDir.path())));
        QCOMPARE(QCoreApplication::translate("QPlatformTheme", "OK"), QString::fromUtf8("确定"));
        QCoreApplication::removeTranslator(&fallback);
        QCOMPARE(QCoreApplication::translate("QPlatformTheme", "OK"), QStringLiteral("OK"));

        QTranslator missing;
        QVERIFY(!WidetempLocalization::installQtChineseTranslations(
            *qApp, missing,
            {QDir(emptyAppDir.path()).filePath(QStringLiteral("missing"))}));
    }

    void gatewayDeviceBeforeChannel()
    {
        QTemporaryDir prefs;
        QVERIFY(prefs.isValid());
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,prefs.path());
        auto driver=std::make_unique<FakeDriver>();
        auto *fake=driver.get();
        CanBus bus(nullptr,std::move(driver));
        std::unique_ptr<QWidget> page(canGateway(&bus));
        const auto shots=qEnvironmentVariable("WIDETEMP_CAN_SCREENSHOTS");
        if (!shots.isEmpty()) {
            FluentUI::applyTheme(false);
            page->resize(760,580);
            page->show();
            QCoreApplication::processEvents();
            QVERIFY(page->grab().save(shots+"/device.png"));
        }
        auto *device=page->findChild<QPushButton *>("canDeviceToggle");
        auto *list=page->findChild<QWidget *>("canChannelList");
        auto *start=page->findChild<QPushButton *>("canStart0");
        auto *stop=page->findChild<QPushButton *>("canStop0");
        auto *all=page->findChild<QPushButton *>("canStart2");
        auto *stopAll=page->findChild<QPushButton *>("canStop2");
        auto *index=page->findChild<QComboBox *>("canDeviceIndex");
        QVERIFY(device && list && start && stop && all && stopAll && index);
        QVERIFY(!page->findChild<QLabel *>("canDeviceStatus"));
        QVERIFY(list->isHidden());
        bus.openChannel({});
        QVERIFY(!bus.busy());
        fake->failOpen=true;
        device->click();
        QTRY_VERIFY(!bus.busy());
        QVERIFY(list->isHidden() && !bus.deviceOpen());
        fake->failOpen=false;
        device->click();
        QTRY_VERIFY(bus.deviceOpen());
        QVERIFY(!list->isHidden() && start->isEnabled() && !stop->isEnabled());
        if (!shots.isEmpty()) {
            QCoreApplication::processEvents();
            QVERIFY(page->grab().save(shots+"/channels.png"));
        }
        QCOMPARE(fake->channelAttempts.load(),0);
        QVERIFY(!bus.ready() && !index->isEnabled());
        const auto prompt=[&](QPushButton *button,bool accept) {
            QTimer::singleShot(0,page.get(),[accept,shots] {
                auto *dialog=qobject_cast<QDialog *>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                const auto speed=dialog->findChild<QComboBox *>("canRate")->currentData().toInt();
                if (!accept && !shots.isEmpty()) dialog->grab().save(shots+"/configure.png");
                if (accept) dialog->findChild<QPushButton *>("canConfirm")->click();
                else dialog->reject();
                QCOMPARE(speed,250);
            });
            button->click();
        };
        prompt(start,false);
        QCOMPARE(fake->channelAttempts.load(),0);
        fake->failChannel=true;
        prompt(start,true);
        QTRY_VERIFY(!bus.busy());
        QVERIFY(bus.deviceOpen() && !bus.ready() && start->isEnabled());
        fake->failChannel=false;
        prompt(start,true);
        QTRY_VERIFY(bus.ready());
        QVERIFY(!start->isEnabled() && stop->isEnabled());
        stop->click();
        QTRY_VERIFY(!bus.busy());
        QVERIFY(!bus.ready() && bus.deviceOpen() && start->isEnabled());
        prompt(all,true);
        QTRY_COMPARE(bus.runningMask(),3);
        page->findChild<QRadioButton *>("canRoute1")->click();
        QTRY_COMPARE(bus.selected(),1);
        stop->click();
        QTRY_COMPARE(bus.runningMask(),2);
        QVERIFY(bus.ready());
        stopAll->click();
        QTRY_COMPARE(bus.runningMask(),0);
        prompt(start,true);
        QTRY_VERIFY(bus.ready());
        device->click();
        QTRY_VERIFY(!bus.busy());
        QVERIFY(!bus.ready() && !bus.deviceOpen() && list->isHidden());
        device->click();
        QTRY_VERIFY(bus.deviceOpen());
        fake->disconnected=true;
        QTRY_VERIFY(!bus.deviceOpen());
        QVERIFY(list->isHidden());
    }

    void canSenderSafetyAndDisconnect()
    {
        auto driver=std::make_unique<FakeDriver>();
        auto *fake=driver.get();
        CanBus bus(nullptr,std::move(driver));
        CanSender sender(&bus);
        cansenderwidget widget;
        widget.setSender(&sender);

        auto *normal = widget.findChild<QPushButton *>("temperatureLevel0");
        auto *first = widget.findChild<QPushButton *>("temperatureLevel1");
        auto *second = widget.findChild<QPushButton *>("temperatureLevel2");
        auto *btnStart = widget.findChild<QPushButton *>(QStringLiteral("btnStartSend"));
        auto *btnStop = widget.findChild<QPushButton *>(QStringLiteral("btnstopsend"));
        auto *status = widget.findChild<QLabel *>(QStringLiteral("lblSendStatus"));
        auto *status1 = widget.findChild<QLabel *>(QStringLiteral("lblSendStatus1"));
        QVERIFY(normal && first && second && btnStart && btnStop && status && status1);
        auto *temp = widget.findChild<QLineEdit *>("canTemperature");
        QVERIFY(temp);
        QCOMPARE(temp->text(), QStringLiteral("25"));
        QVERIFY(normal->isChecked());
        QVERIFY(!btnStart->isEnabled());
        bus.openDevice(0);
        QTRY_VERIFY(bus.deviceOpen());
        bus.openChannel({});
        QTRY_VERIFY(bus.writable());
        auto clickModal = [](QMessageBox::StandardButton btn) {
            QTimer::singleShot(10, [btn] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                    const auto close = qScopeGuard([box] { if (box->isVisible()) box->reject(); });
                    QVERIFY(!box->iconPixmap().isNull());
                    QVERIFY(box->button(QMessageBox::Yes) && box->button(QMessageBox::Cancel));
                    QVERIFY(box->button(QMessageBox::Yes)->property("destructivePrimary").toBool());
                    QCOMPARE(box->defaultButton(), box->button(QMessageBox::Cancel));
                    QCOMPARE(box->escapeButton(), box->button(QMessageBox::Cancel));
                    box->button(btn)->click();
                }
            });
        };

        QVERIFY(first->text().contains("80"));
        QVERIFY(second->text().contains("120"));
        second->click();
        QCOMPARE(temp->text(), QStringLiteral("120"));
        temp->selectAll();
        QTest::keyClick(temp, Qt::Key_Backspace);
        QVERIFY(!btnStart->isEnabled());
        QTest::keyClicks(temp, "201");
        QVERIFY(!btnStart->isEnabled());
        temp->selectAll();
        QTest::keyClicks(temp, "42");
        QVERIFY(btnStart->isEnabled() && !second->isChecked());
        widget.setAlarmThresholds(25, 105);
        QCOMPARE(temp->text(), QStringLiteral("42"));
        clickModal(QMessageBox::Yes);
        btnStart->click();
        QVERIFY(temp->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(status1->text().contains("42"), 1800);
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            QMutexLocker lock(&fake->mutex);
            return fake->outgoing.size() >= 4;
        })(), 2400);
        btnStop->click();
        QVERIFY(temp->isEnabled());
        // The fake driver records a frame before its queued completion enables
        // the next confirmation. A click while still pending is ignored.
        QTRY_VERIFY(!bus.pending() && btnStart->isEnabled());
        {
            QMutexLocker lock(&fake->mutex);
            for (int i = 0; i < 4; ++i)
                QCOMPARE(fake->outgoing.at(i).first, i % 2 ? 0x10ff0000u : 0x10fe0000u);
            for (int i = 0; i < 2; ++i) {
                const auto interval = std::chrono::duration_cast<std::chrono::milliseconds>(
                    fake->sentAt.at(i + 2) - fake->sentAt.at(i)).count();
                QVERIFY(interval >= 750 && interval <= 1400);
            }
            QCOMPARE(quint8(fake->outgoing.first().second.at(3)), quint8(42 + 40));
            fake->outgoing.clear();
        }
        QVERIFY(first->text().contains("25"));
        QVERIFY(second->text().contains("105"));
        first->click();
        QVERIFY(first->isChecked() && !normal->isChecked());
        clickModal(QMessageBox::Cancel);
        btnStart->click();
        QVERIFY(!btnStop->isEnabled());
        second->click();
        QVERIFY(btnStart->isEnabled());
        QTimer::singleShot(0, &widget, [&widget] { widget.setAlarmThresholds(75, 110); });
        clickModal(QMessageBox::Yes);
        btnStart->click();
        QVERIFY(!btnStop->isEnabled());
        QVERIFY(second->text().contains("110"));
        QCOMPARE(temp->text(), QStringLiteral("110"));
        clickModal(QMessageBox::Yes);
        btnStart->click();
        QTRY_VERIFY_WITH_TIMEOUT(status1->text().contains("110"), 1800);
        {
            QMutexLocker lock(&fake->mutex);
            QVERIFY(!fake->outgoing.isEmpty());
            QCOMPARE(quint8(fake->outgoing.first().second.at(3)), quint8(110 + 40));
        }
        const auto frameCount = [&] {
            QMutexLocker lock(&fake->mutex);
            return fake->outgoing.size();
        };
        const auto sentTemperature = [&](qsizetype start, int degrees) {
            QMutexLocker lock(&fake->mutex);
            for (auto i = start; i < fake->outgoing.size(); ++i) {
                const auto &frame = fake->outgoing.at(i);
                if (frame.first == 0x10fe0000u && quint8(frame.second.at(3)) == degrees + 40)
                    return true;
            }
            return false;
        };
        QVERIFY(temp->isEnabled() && normal->isEnabled() && first->isEnabled() && second->isEnabled());
        auto start = frameCount();
        temp->selectAll();
        QTest::keyClicks(temp, "3");
        QTRY_VERIFY_WITH_TIMEOUT(status1->text().contains("发送温度：3 ℃"), 1800);
        QVERIFY(sentTemperature(start, 3));
        start = frameCount();
        QTest::keyClicks(temp, "6");
        QTRY_VERIFY_WITH_TIMEOUT(status1->text().contains("发送温度：36 ℃"), 1800);
        QVERIFY(sentTemperature(start, 36));

        temp->selectAll();
        QTest::keyClick(temp, Qt::Key_Backspace);
        for (const auto &input : {QString(), QStringLiteral("201")}) {
            if (!input.isEmpty()) QTest::keyClicks(temp, input);
            QCOMPARE(temp->text(), input);
            start = frameCount();
            // Two time frames span at least one skipped temperature slot.
            QTRY_VERIFY_WITH_TIMEOUT(frameCount() >= start + 2 && !bus.pending(), 2800);
            QVERIFY(widget.isSending());
            QCOMPARE(status->text(), QStringLiteral("仅校时，等待有效温度"));
            QVERIFY(status1->text().contains("发送时间"));
            QMutexLocker lock(&fake->mutex);
            for (auto i = start; i < fake->outgoing.size(); ++i)
                QCOMPARE(fake->outgoing.at(i).first, 0x10ff0000u);
        }
        start = frameCount();
        normal->click();
        QTRY_VERIFY_WITH_TIMEOUT(status1->text().contains("发送温度：25"), 1800);
        QCOMPARE(status->text(), QStringLiteral("● 正在发送"));
        QVERIFY(sentTemperature(start, 25));
        first->click();
        QTRY_VERIFY_WITH_TIMEOUT(status1->text().contains("发送温度：75"), 1800);
        second->click();
        QTRY_VERIFY_WITH_TIMEOUT(status1->text().contains("发送温度：110"), 1800);
        QVERIFY(widget.isSending());
        widget.setAlarmThresholds(80, 120);
        QVERIFY(!btnStop->isEnabled());
        QVERIFY(btnStart->isEnabled());
        QTimer::singleShot(0, &bus, [&bus] { bus.close(); });
        clickModal(QMessageBox::Yes);
        btnStart->click();
        QVERIFY(!btnStop->isEnabled());
        QVERIFY(normal->isChecked());
        QCOMPARE(temp->text(), QStringLiteral("25"));
        QTRY_VERIFY(!bus.busy());
        bus.openDevice(0);
        QTRY_VERIFY(bus.deviceOpen());
        bus.openChannel({});
        QTRY_VERIFY(bus.writable());
        QVERIFY(!btnStop->isEnabled());
        clickModal(QMessageBox::Yes);
        btnStart->click();
        QVERIFY(second->isEnabled());
        QVERIFY(!btnStart->isEnabled());
        QVERIFY(btnStop->isEnabled());
        QCOMPARE(status->text(), QStringLiteral("● 正在发送"));

        // Timer drives temperature/time frames; failure clears the per-frame
        // status instead of leaving a stale successful frame description.
        QTRY_VERIFY_WITH_TIMEOUT(status1->text().contains(QStringLiteral("发送温度")), 1800);
        QTRY_VERIFY_WITH_TIMEOUT(status1->text().contains(QStringLiteral("发送时间")), 1800);
        fake->failTx=true;
        QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("发送失败")),1800);
        QVERIFY(!btnStop->isEnabled());
        fake->failTx=false;
        clickModal(QMessageBox::Yes);
        btnStart->click();
        QVERIFY(btnStop->isEnabled());
        bus.close();
        QVERIFY(!btnStart->isEnabled());
        QVERIFY(!btnStop->isEnabled());
        QTRY_VERIFY(!bus.busy());
        bus.openDevice(0);
        QTRY_VERIFY(bus.deviceOpen());
        bus.openChannel({1,250,true});
        QTRY_VERIFY(bus.ready());
        QVERIFY(!btnStart->isEnabled());
    }
};

QTEST_MAIN(DesktopUxTest)
#include "desktop_ux_test.moc"
