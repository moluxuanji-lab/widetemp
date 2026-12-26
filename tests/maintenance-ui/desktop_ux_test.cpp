// SPDX-License-Identifier: GPL-3.0-or-later
#include "cansender.h"
#include "cangateway.h"
#include "cansenderwidget.h"
#include "configmanager.h"
#include "../can/fakedriver.h"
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
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include <QTranslator>
#include <QUdpSocket>
#include <QtTest>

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
        // Verify the spin arrow resource actually paints accent pixels in light theme.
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
                if (qAbs(c.red() - 0x00) <= 6 && qAbs(c.green() - 0x5f) <= 6
                    && qAbs(c.blue() - 0xb8) <= 6) {
                    arrowPainted = true;
                    break;
                }
            }
        }
        QVERIFY2(arrowPainted, "spin arrow accent glyph was not painted");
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

        auto *warn = widget.findChild<QLabel *>(QStringLiteral("canSenderSimWarning"));
        auto *chkSim = widget.findChild<QCheckBox *>(QStringLiteral("chkEnableSimulation"));
        auto *chkHigh = widget.findChild<QCheckBox *>(QStringLiteral("chkAllowHighTemp"));
        auto *spinTemp = widget.findChild<QSpinBox *>(QStringLiteral("spinTemp"));
        auto *comboCab = widget.findChild<QComboBox *>(QStringLiteral("comboCabinet"));
        auto *btnStart = widget.findChild<QPushButton *>(QStringLiteral("btnStartSend"));
        auto *btnStop = widget.findChild<QPushButton *>(QStringLiteral("btnstopsend"));
        auto *status = widget.findChild<QLabel *>(QStringLiteral("lblSendStatus"));
        auto *status1 = widget.findChild<QLabel *>(QStringLiteral("lblSendStatus1"));
        QVERIFY(warn && chkSim && chkHigh && spinTemp && comboCab && btnStart && btnStop && status && status1);
        QVERIFY(!chkSim->isEnabled() && !chkHigh->isEnabled());
        bus.openDevice(0);
        QTRY_VERIFY(bus.deviceOpen());
        bus.openChannel({});
        QTRY_VERIFY(bus.writable());
        QVERIFY(chkSim->isEnabled() && chkHigh->isEnabled());
        QVERIFY(warn->text().contains(QStringLiteral("▲ 警示")));
        QVERIFY(!chkSim->isChecked());
        QVERIFY(!chkHigh->isChecked());
        QVERIFY(!btnStart->isEnabled());
        QVERIFY(!btnStop->isEnabled());
        QCOMPARE(spinTemp->value(), 25);
        QCOMPARE(spinTemp->maximum(), 79);
        QCOMPARE(comboCab->count(), 4);
        QCOMPARE(comboCab->itemText(0), QStringLiteral("1号电池柜"));
        QCOMPARE(comboCab->itemText(3), QStringLiteral("4号电池柜"));

        auto clickModal = [](QMessageBox::StandardButton btn) {
            QTimer::singleShot(10, [btn] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                    if (auto *b = box->button(btn))
                        b->click();
                }
            });
        };

        // Cancelling simulation confirmation keeps it unchecked.
        clickModal(QMessageBox::Cancel);
        chkSim->click();
        QVERIFY(!chkSim->isChecked());
        QVERIFY(!btnStart->isEnabled());

        // Cancelling high-temperature confirmation keeps the 0..79 ℃ range.
        clickModal(QMessageBox::Cancel);
        chkHigh->click();
        QVERIFY(!chkHigh->isChecked());
        QCOMPARE(spinTemp->maximum(), 79);
        QCOMPARE(spinTemp->value(), 25);

        // Confirming high temp raises max to 200; unchecking clamps back to 79.
        auto *tempEdit = widget.findChild<QLineEdit *>(QStringLiteral("spinTemp"));
        auto *tempInc = widget.findChild<QPushButton *>(QStringLiteral("canTemperatureIncrease"));
        QVERIFY(tempEdit && tempInc);
        // Bug #6: programmatic/UIA setText must sync to the backing QSpinBox model.
        tempEdit->setText(QStringLiteral("42"));
        QCOMPARE(spinTemp->value(), 42);
        tempEdit->setText(QStringLiteral("999"));
        QCOMPARE(spinTemp->value(), 42);
        // Bug #1: toggling high-temp at boundary value 79 must immediately sync '+'.
        spinTemp->setValue(79);
        QCOMPARE(tempEdit->text(), QStringLiteral("79"));
        QVERIFY(!tempInc->isEnabled());
        clickModal(QMessageBox::Yes);
        chkHigh->click();
        QVERIFY(chkHigh->isChecked());
        QCOMPARE(spinTemp->maximum(), 200);
        QCOMPARE(spinTemp->value(), 79);
        QVERIFY(tempInc->isEnabled());
        tempInc->click();
        QCOMPARE(spinTemp->value(), 80);
        QCOMPARE(tempEdit->text(), QStringLiteral("80"));
        spinTemp->setValue(120);
        chkHigh->click();
        QVERIFY(!chkHigh->isChecked());
        QCOMPARE(spinTemp->maximum(), 79);
        QCOMPARE(spinTemp->value(), 79);
        QVERIFY(!tempInc->isEnabled());

        // Confirming simulation enables start; invoke sendTick directly to avoid waiting 1 s.
        clickModal(QMessageBox::Yes);
        chkSim->click();
        QVERIFY(chkSim->isChecked());
        QVERIFY(btnStart->isEnabled());
        spinTemp->setValue(25);
        btnStart->click();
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
        btnStart->click();
        QVERIFY(btnStop->isEnabled());
        bus.close();
        QVERIFY(!chkSim->isChecked());
        QVERIFY(!chkHigh->isChecked());
        QVERIFY(!chkSim->isEnabled() && !chkHigh->isEnabled());
        QVERIFY(!btnStart->isEnabled());
        QVERIFY(!btnStop->isEnabled());
        QTRY_VERIFY(!bus.busy());
        bus.openDevice(0);
        QTRY_VERIFY(bus.deviceOpen());
        bus.openChannel({1,250,true});
        QTRY_VERIFY(bus.ready());
        QVERIFY(!chkSim->isEnabled() && !chkHigh->isEnabled());
        QVERIFY(!btnStart->isEnabled());
    }
};

QTEST_MAIN(DesktopUxTest)
#include "desktop_ux_test.moc"
