// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"
#include "fluentui.h"
#include "detectorcardview.h"
#include "detectorpanel.h"

#include <QApplication>
#include <QDir>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QTest>
#include <cmath>

namespace {
double luminance(const QColor &color)
{
    const auto linear = [](double n) { return n <= 0.04045 ? n / 12.92 : std::pow((n + 0.055) / 1.055, 2.4); };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}

double contrast(const QColor &first, const QColor &second)
{
    const double a = luminance(first), b = luminance(second);
    return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
}
}

class MaintenanceUiTest : public QObject
{
    Q_OBJECT
private slots:
    void layoutThemeAndFocus_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::addColumn<int>("width");
        for (int w : {360, 599, 600, 759, 760, 895, 896, 1050}) {
            QTest::newRow(qPrintable(QStringLiteral("light-%1").arg(w))) << false << w;
            QTest::newRow(qPrintable(QStringLiteral("dark-%1").arg(w))) << true << w;
        }
    }

    void layoutThemeAndFocus()
    {
        QFETCH(bool, dark);
        QFETCH(int, width);
        QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));
        FluentUI::applyTheme(dark);
        const auto palette=QApplication::palette();
        const auto window=palette.color(QPalette::Window);
        const auto base=palette.color(QPalette::Base);
        const auto text=palette.color(QPalette::Text);
        const auto accent=palette.color(QPalette::Highlight);
        const auto accentText=palette.color(QPalette::HighlightedText);
        const auto badge=palette.color(QPalette::AlternateBase);
        ModbusUptimeWidget page;

        page.resize(width, 720);
        page.show();
        QCoreApplication::processEvents();
        auto *scroll = page.findChild<QScrollArea *>("maintenanceOverviewScroll");
        auto *connection = page.findChild<QWidget *>("maintenanceConnectionCard");
        QVERIFY(!page.findChild<QWidget *>("maintenanceVersionsCard"));
        QVERIFY(!page.findChild<QLabel *>("modbusDesktopVersion"));
        auto *state = page.findChild<QLabel *>("modbusUptimeState");
        auto *uptime = page.findChild<QLabel *>("modbusUptimeValue");
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        auto *disconnectButton = page.findChild<QPushButton *>("modbusUptimeDisconnect");
        QVERIFY(scroll && connection && state && uptime);
        QVERIFY(connectButton && disconnectButton);
        QVERIFY(!page.findChild<QWidget *>("maintenanceDiagnosticsCard"));
        QVERIFY(!page.findChild<QPushButton *>("modbusDiagnosticsRefresh"));
        auto *restartButton = page.findChild<QPushButton *>(QStringLiteral("deviceRestartButton"));
        auto *factoryButton = page.findChild<QPushButton *>(QStringLiteral("deviceFactoryRestoreButton"));
        auto *commands = page.findChild<QWidget *>(QStringLiteral("maintenanceCommands"));
        QVERIFY(restartButton && factoryButton && commands);
        QCOMPARE(connectButton->size(), disconnectButton->size());
        QCOMPARE(connectButton->size(), restartButton->size());
        QCOMPARE(connectButton->size(), factoryButton->size());
        QVERIFY(!restartButton->isEnabled());
        QVERIFY(!factoryButton->isEnabled());
        const int top = connectButton->mapTo(commands, QPoint()).y();
        QCOMPARE(disconnectButton->mapTo(commands, QPoint()).y(), top);
        const int restartTop = restartButton->mapTo(commands, QPoint()).y();
        const int factoryTop = factoryButton->mapTo(commands, QPoint()).y();
        if (width < 520) {
            QVERIFY(restartTop > top);
            QCOMPARE(factoryTop, restartTop);
        } else {
            QCOMPARE(restartTop, top);
            QCOMPARE(factoryTop, top);
        }
        for (auto *button : {connectButton, disconnectButton, restartButton, factoryButton}) {
            const auto right = button->mapTo(scroll->viewport(), button->rect().bottomRight()).x();
            QVERIFY(right < scroll->viewport()->width());
        }
        QCOMPARE(scroll->horizontalScrollBar()->maximum(),0);
        auto *firstCard=page.findChild<QWidget *>("detectorCard1");
        QVERIFY(firstCard&&firstCard->width()>=DetectorCards::Card::MinWidth);
        // The actual narrow maintenance page must leave enough space for
        // the complete built-in units, not solve clipping by scrolling.
        const auto cardRight=firstCard->mapTo(scroll->viewport(),firstCard->rect().bottomRight()).x();
        QVERIFY(cardRight<scroll->viewport()->width());
        QCOMPARE(uptime->text(), QStringLiteral("–"));
        for (auto name : {"modbusAppVersion", "modbusBootVersion"})
            QCOMPARE(page.findChild<QLabel *>(name)->text(), QStringLiteral("–"));
        auto *board = page.findChild<QLabel *>("modbusBoardStatus");
        auto *faults = page.findChild<QLabel *>("modbusBoardFaults");
        auto *innerPage = page.findChild<QWidget *>("maintenanceOverviewPage");
        QVERIFY(board && faults && innerPage);
        const int innerW = innerPage->width();
        const int edge = innerW < 330 ? 6 : innerW < 600 ? 16 : innerW < 896 ? 20 : 24;
        const bool expectWide = (innerW - 2 * edge) >= 720;
        if (expectWide) {
            QCOMPARE(board->mapTo(&page, QPoint()).y(), faults->mapTo(&page, QPoint()).y());
        } else {
            QCOMPARE(board->mapTo(&page, QPoint()).x(), faults->mapTo(&page, QPoint()).x());
            QVERIFY(faults->mapTo(&page, QPoint()).y() > board->mapTo(&page, board->rect().bottomLeft()).y());
            QVERIFY(faults->width() >= board->width());
        }
        auto *snapshot = page.findChild<QLabel *>("configDeviceSnapshot");
        auto *read = page.findChild<QPushButton *>("configReadDevice");
        QVERIFY(snapshot && read);
        auto *load = page.findChild<QPushButton *>("configLoadDraft");
        QVERIFY(load);
        QVERIFY(qAbs(snapshot->geometry().center().y() - load->geometry().center().y()) <= 1);
        QVERIFY(snapshot->geometry().right() < load->geometry().left());
        QVERIFY(load->geometry().bottom() < read->geometry().top());
        QCOMPARE(page.findChild<QPushButton *>("configLoadDraft")->text(), QStringLiteral("导入"));
        QCOMPARE(page.findChild<QPushButton *>("configSaveDraft")->text(), QStringLiteral("导出"));
        QCOMPARE(state->text(), QStringLiteral("未连接"));
        QVERIFY(connectButton->isEnabled());
        QVERIFY(!disconnectButton->isEnabled());
        QVERIFY(contrast(state->palette().color(QPalette::WindowText),
                         connection->palette().color(QPalette::Base)) >= 4.5);

        auto *app=connection->findChild<QLabel *>("modbusAppVersion");
        auto *boot=connection->findChild<QLabel *>("modbusBootVersion");
        auto *config=scroll->findChild<QWidget *>("maintenanceConfigSection");
        QVERIFY(app && boot && config);
        QVERIFY(app->isVisible() && boot->isVisible() && config->isVisible());
        QVERIFY(boot->y()>app->y());
        if (expectWide)
            QVERIFY(app->x()>uptime->x());
        else
            QVERIFY(app->y()>uptime->y());
        QVERIFY(config->y()>=connection->geometry().bottom());

        connectButton->setFocus(Qt::TabFocusReason); // do not activate controls or open any connection
        QTRY_VERIFY(connectButton->hasFocus());
        QWidget *next = connectButton->nextInFocusChain();
        while (!qobject_cast<QPushButton *>(next) && next != connectButton)
            next = next->nextInFocusChain();
        QCOMPARE(next, disconnectButton);

        const auto capture = page.grab();
        const auto pixels = capture.toImage();
        const qreal dpr = capture.devicePixelRatio();
        const QPoint surface = connection->mapTo(&page, QPoint(connection->width() - 12, 25));
        QCOMPARE(pixels.pixelColor((QPointF(surface) * dpr).toPoint()), base);
        QCOMPARE(pixels.pixelColor((QPointF(3, 3) * dpr).toPoint()), window);
        const auto buttonSurface = connectButton->mapTo(&page, QPoint(10, connectButton->height() / 2));
        const auto badgeSurface = state->mapTo(&page, QPoint(3, state->height() / 2));
        QCOMPARE(pixels.pixelColor((QPointF(buttonSurface) * dpr).toPoint()), accent);
        QCOMPARE(pixels.pixelColor((QPointF(badgeSurface) * dpr).toPoint()), badge);
        QVERIFY(contrast(accent, accentText) >= 4.5);
        QVERIFY(contrast(badge, text) >= 4.5);
        const QString screenshots = qEnvironmentVariable("WIDETEMP_MAINTENANCE_SCREENSHOTS");
        if (!screenshots.isEmpty()) {
            const auto file = QString::fromLatin1(QTest::currentDataTag()) + QStringLiteral(".png");
            QVERIFY(capture.save(QDir(screenshots).filePath(file)));
        }

        // Stretch the displayed text only; this does not test any communication behavior.
        state->setText(QStringLiteral("界面长文字检查，").repeated(15));
        QCoreApplication::processEvents();
        QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        const auto target = connectButton->mapTo(scroll->viewport(), connectButton->rect().bottomRight());
        QVERIFY(target.x() < scroll->viewport()->width());
    }
    void detectorCardGeometryAndColors_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::addColumn<int>("width");
        QTest::newRow("light-mid") << false << 710;
        QTest::newRow("dark-mid") << true << 710;
        QTest::newRow("light-boundary") << false << 760;
        QTest::newRow("dark-boundary") << true << 760;
        QTest::newRow("light-wide") << false << 820;
        QTest::newRow("dark-wide") << true << 820;
        QTest::newRow("light-narrow") << false << DetectorCards::Card::MinWidth;
        QTest::newRow("dark-narrow") << true << DetectorCards::Card::MinWidth;
    }

    void detectorCardGeometryAndColors()
    {
        using namespace DetectorCards;
        QFETCH(bool,dark); QFETCH(int,width);
        FluentUI::applyTheme(dark);
        Grid grid(nullptr);
        auto *card=new Card(1,&grid);
        auto *other=new Card(2,&grid);
        grid.addCard(card); grid.addCard(other); grid.setCount(2);
        grid.resize(width,grid.height()); grid.show();
        QCoreApplication::processEvents();
        if (width<760)
            QVERIFY(other->y()>card->y());
        else
            QCOMPARE(other->y(),card->y());
        auto *alarm=card->findChild<QLabel *>("detector1Alarm");
        auto *temperature=card->findChild<QLabel *>("detector1Temperature");
        auto *smoke=card->findChild<QLabel *>("detector1Smoke");
        auto *co=card->findChild<QLabel *>("detector1Co");
        auto *coUnit=card->findChild<QLabel *>("detector1CoUnit");
        auto *smokeUnit=card->findChild<QLabel *>("detector1SmokeUnit");
        auto *coFault=card->findChild<QLabel *>("detector1CoFault");
        QVERIFY(alarm&&temperature&&smoke&&co&&coUnit&&smokeUnit&&coFault);
        QVERIFY(!card->findChild<QLabel *>("detector1Fault"));
        card->showUnits({});
        State mock;
        mock.link=Link::Online; mock.current=true; mock.values={-40,516,2047}; mock.faults={false,false,false};
        const auto geometry=card->geometry();
        const QString shotDir=qEnvironmentVariable("WIDETEMP_CARD_SCREENSHOTS");
        for (const auto mode:{Alarm::Clear,Alarm::Level1,Alarm::Level2}) {
            mock.alarm=mode;
            for (int bits=0;bits<8;++bits) {
                for(int field=0;field<3;++field) mock.faults[field]=(bits & (1<<field))!=0;
                card->showState(mock);
                QCoreApplication::processEvents();
                QCOMPARE(card->geometry(),geometry);
                QCOMPARE(temperature->text(),QStringLiteral("-40.0"));
                QCOMPARE(smoke->text(),QStringLiteral("516.0"));
                QCOMPARE(co->text(),QStringLiteral("2047.0"));
                QCOMPARE(coFault->text(),bits&4?QStringLiteral("一氧化碳故障"):QString{});
                QVERIFY(co->x()+co->width()<=coUnit->x());
                QVERIFY(coUnit->x()+coUnit->width()<=coUnit->parentWidget()->width());
                QVERIFY2(coUnit->text()==QStringLiteral("ppm"),
                    qPrintable(QStringLiteral("ppm elided: %1, number %2px/%3px, unit %4px at card %5px")
                    .arg(coUnit->text()).arg(co->width()).arg(co->font().pixelSize()).arg(coUnit->width()).arg(card->width())));
                QCOMPARE(smokeUnit->text(),QStringLiteral("mg/m³"));
                QCOMPARE(co->y()+QFontMetrics(co->font()).ascent(),
                         coUnit->y()+QFontMetrics(coUnit->font()).ascent());
                const auto pal=QApplication::palette();
                const auto col=colors(pal,false,mock.link,mock.alarm);
                QVERIFY(contrast(col.ink,col.bg)>=4.5);
                QVERIFY(contrast(col.alarm,col.bg)>=4.5);
                QVERIFY(contrast(col.warn,col.bg)>=4.5);
                const auto pix=card->grab();
                QCOMPARE(pix.toImage().pixelColor(qRound(9*pix.devicePixelRatio()),qRound(66*pix.devicePixelRatio())),col.bg);
                // P3 regression: Level-1 amber card fault marker must contrast visually against card bg.
                if (mode==Alarm::Level1 && (bits & 4)) {
                    const QImage fImg = coFault->grab().toImage();
                    const QColor badgeBg = fImg.pixelColor(fImg.width() / 2, qRound(2 * fImg.devicePixelRatio()));
                    const QColor edge = fImg.pixelColor(fImg.width() / 2, 0);
                    QVERIFY(contrast(edge, col.bg) >= 3.0);
                    QVERIFY(contrast(edge, badgeBg) >= 3.0);
                    QVERIFY2(badgeBg != col.bg, "Level-1 fault badge blended into card background");
                    QVERIFY(contrast(col.warn, badgeBg) >= 4.5);
                }
                if (mode==Alarm::Level2&&bits==7&&!shotDir.isEmpty())
                    QVERIFY(pix.save(QDir(shotDir).filePath(QString::fromLatin1(QTest::currentDataTag())+QStringLiteral("-preview-L2.png"))));
            }
        }
        namespace Units=DetectorReadoutStyle;
        Units::Units longPresets{};
        const std::array<QString,3> labels{QStringLiteral("摄氏度"),QStringLiteral("毫克/立方米"),QStringLiteral("百万分之一")};
        const std::array<const char *,3> unitIds{"detector1TemperatureUnit","detector1SmokeUnit","detector1CoUnit"};
        for (int i=0;i<3;++i) {
            longPresets[i].selection=int(Units::presets(static_cast<Units::Metric>(i)).indexOf(labels[i]));
            QVERIFY(longPresets[i].selection>=0);
        }
        card->showUnits(longPresets);
        QCoreApplication::processEvents();
        for (int i=0;i<3;++i) {
            auto *unitLabel=card->findChild<QLabel *>(unitIds[i]);
            QVERIFY(unitLabel&&unitLabel->isVisible());
            QCOMPARE(unitLabel->text(),labels[i]);
            QVERIFY2(QFontMetrics(unitLabel->font()).horizontalAdvance(labels[i])<=unitLabel->width(),
                     qPrintable(labels[i]+QStringLiteral(" did not fit unit box")));
            QVERIFY(unitLabel->mapTo(card,unitLabel->rect().bottomRight()).x()<card->width()-5);
        }
        QVERIFY(co->mapTo(card,co->rect().bottomRight()).x()<card->width()-5);
        QCOMPARE(card->geometry(),geometry);
        auto custom=DetectorReadoutStyle::Units{};
        const auto longLabel=QStringLiteral("自定义探头单位").repeated(2);
        custom[DetectorReadoutStyle::Co]={int(DetectorReadoutStyle::presets(DetectorReadoutStyle::Co).size()),longLabel};
        card->showUnits(custom);
        QCoreApplication::processEvents();
        QCOMPARE(co->text(),QStringLiteral("2047.0"));
        QCOMPARE(coUnit->accessibleName(),longLabel);
        QVERIFY(coUnit->toolTip().contains(longLabel));
        QCOMPARE(card->geometry(),geometry);
        card->showUnits({});
        auto *stale=card->findChild<QLabel *>("detector1Stale");
        QVERIFY(stale && !stale->isVisible());
        mock.link=Link::Offline;
        card->showState(mock);
        QCOMPARE(card->geometry(),geometry);
        QCOMPARE(alarm->text(),QStringLiteral("二级火警")); // Injected display state, not an actual Modbus reading.
        QVERIFY(stale->isVisible());
        const auto offline=colors(QApplication::palette(),false,mock.link,mock.alarm);
        QCOMPARE(offline.bg,QApplication::palette().color(QPalette::AlternateBase));
        QVERIFY(offline.bg != QApplication::palette().color(QPalette::Base));
        QVERIFY(contrast(offline.alarm,offline.bg)>=4.5);
        QVERIFY(contrast(offline.ink,offline.bg)>=4.5);
        QVERIFY(contrast(offline.pillInk,offline.pill)>=4.5);
        const auto neutral=card->grab();
        QCOMPARE(neutral.toImage().pixelColor(qRound(9*neutral.devicePixelRatio()),qRound(66*neutral.devicePixelRatio())),offline.bg);
        if (!shotDir.isEmpty())
            QVERIFY(neutral.save(QDir(shotDir).filePath(QString::fromLatin1(QTest::currentDataTag())+QStringLiteral("-preview-offline.png"))));
        auto system=QApplication::palette();
        system.setColor(QPalette::Base,QColor(0,20,10));
        system.setColor(QPalette::Text,QColor(240,250,100));
        const auto forced=colors(system,true,mock.link,mock.alarm);
        QCOMPARE(forced.bg,system.color(QPalette::Base));
        QCOMPARE(forced.alarm,system.color(QPalette::Text));
        QCOMPARE(forced.warn,system.color(QPalette::Text));
        card->showState(State{});
        QCOMPARE(alarm->text(),QStringLiteral("火警未知"));
        QCOMPARE(co->text(),QStringLiteral("—"));
        QCOMPARE(coFault->text(),QStringLiteral("故障未知"));
    }

    void cardReadingsAndFaultMemoryAreIndependent()
    {
        using namespace DetectorTelemetry;
        DetectorPanel panel;
        auto *hint = panel.findChild<QLabel *>("detectorEmptyHint");
        QVERIFY(hint && !hint->isHidden());
        panel.setSessionActive(true);
        panel.resetReadoutCache();
        QVERIFY(hint->isHidden());
        panel.setUnavailable(QStringLiteral("当前固件未提供探测器数据"));
        QVERIFY(hint->isHidden());
        QCOMPARE(panel.findChild<QLabel *>("modbusDetectorState")->text(), QStringLiteral("当前固件未提供探测器数据"));
        panel.setUnavailable(QStringLiteral("连接已断开"), true); // Automatic retry still active.
        QVERIFY(hint->isHidden());
        panel.setSessionActive(false);
        QVERIFY(!hint->isHidden());
        panel.setSessionActive(true);
        panel.resize(710,560);
        panel.show();
        auto text=[&](const char *id){ return panel.findChild<QLabel *>(id)->text(); };
        Snapshot src;
        src.receivedUtc=QDateTime::currentDateTimeUtc();
        src.detectorCount=2;
        src.detectors[0]={LinkState::Online,true,33,0,25,0};
        src.detectors[1]={LinkState::Online,true,45,50,5,0x02};
        panel.present(src);
        auto *snapshotState = panel.findChild<QLabel *>("modbusDetectorState");
        QVERIFY(snapshotState);
        QVERIFY(hint->isHidden());
        QCOMPARE(panel.findChild<QLabel *>("detector1Link")->accessibleDescription(), QStringLiteral("火警未知"));
        QVERIFY(QRegularExpression(QStringLiteral(R"(^快照时间（\d{2}:\d{2}:\d{2}）$)")).match(snapshotState->text()).hasMatch());
        QVERIFY(!snapshotState->wordWrap());
        QVERIFY(snapshotState->height() <= QFontMetrics(snapshotState->font()).height() + 14);
        QCOMPARE(text("detector1Smoke"),QStringLiteral("0.0"));
        QCOMPARE(text("detector2Smoke"),QStringLiteral("—")); // No independently valid smoke value.
        QCOMPARE(text("detector2SmokeFault"),QStringLiteral("烟雾故障"));
        src.detectors[0]={LinkState::Online,true,100,12,28,0x08};
        panel.present(src);
        QCOMPARE(text("detector1Temperature"),QStringLiteral("—"));
        QCOMPARE(text("detector1TemperatureFault"),QStringLiteral("温度故障"));
        QCOMPARE(text("detector1Smoke"),QStringLiteral("12.0"));
        src.detectors[0]={LinkState::Offline};
        panel.present(src);
        QCOMPARE(text("detector1Link"),QStringLiteral("离线"));
        QCOMPARE(text("detector1Temperature"),QStringLiteral("33.0"));
        QCOMPARE(text("detector1TemperatureFault"),QStringLiteral("温度故障"));
        QCOMPARE(text("detector1Smoke"),QStringLiteral("12.0"));
        QCOMPARE(text("detector1Alarm"),QStringLiteral("火警未知"));
        src.detectors[0]={LinkState::Masked};
        panel.present(src);
        QCOMPARE(text("detector1Link"),QStringLiteral("已屏蔽"));
        src.detectors[0]={LinkState::Offline};
        panel.present(src);
        QCOMPARE(text("detector1Temperature"),QStringLiteral("—"));
        panel.setUnavailable(QStringLiteral("连接已断开"),true);
        QCOMPARE(text("detector2Temperature"),QStringLiteral("45.0"));
        // The slot can go offline and be repopulated without changing the
        // controller IP or losing its TCP connection. Do not inherit readings.
        src.detectors[1]={LinkState::Offline};
        panel.present(src);
        QCOMPARE(text("detector2Temperature"),QStringLiteral("45.0"));
        src.detectors[1]={LinkState::Online,true,75,70,2,0x08};
        panel.present(src);
        src.detectors[1]={LinkState::Offline};
        panel.present(src);
        QCOMPARE(text("detector2Temperature"),QStringLiteral("—"));
        QCOMPARE(text("detector2TemperatureFault"),QStringLiteral("温度故障"));
        QCOMPARE(text("detector2Smoke"),QStringLiteral("70.0"));
        panel.resetReadoutCache();
        QCOMPARE(text("detector2Temperature"),QStringLiteral("—"));
        QCOMPARE(text("detector2SmokeFault"),QStringLiteral("故障未知"));

        // Verify single-line snapshot badge keeps zero horizontal scroll on narrow maintenance pages.
        ModbusUptimeWidget page;
        page.show();
        auto *scroll = page.findChild<QScrollArea *>("maintenanceOverviewScroll");
        auto *pagePanel = page.findChild<DetectorPanel *>();
        QVERIFY(scroll && pagePanel);
        for (int width : {360, 480, 640}) {
            page.resize(width, 480);
            pagePanel->present(src);
            QCoreApplication::processEvents();
            auto *state = pagePanel->findChild<QLabel *>("modbusDetectorState");
            QVERIFY(state && !state->wordWrap());
            QVERIFY(state->height() <= QFontMetrics(state->font()).height() + 14);
            QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        }
    }

};

QTEST_MAIN(MaintenanceUiTest)
#include "maintenance_ui_test.moc"
