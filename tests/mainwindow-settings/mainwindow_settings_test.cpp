// SPDX-License-Identifier: GPL-3.0-or-later
#include "configmanager.h"
#include "detectorreadoutstyle.h"
#include "fluentui.h"
#include "localpreferences.h"
#include "mainwindow.h"
#include "maintenanceendpoint.h"
#include "canreceiverwidget.h"
#include "networkmanager.h"

#include <QComboBox>
#include <QFocusFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QAccessible>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextEdit>
#include <array>
#include <QTemporaryDir>
#include <QtTest>
#include <QTabWidget>
#include <QToolButton>
#include <QListWidget>

namespace {
bool hasLabelText(const QWidget &root, const QString &needle)
{
    for (const auto *label : root.findChildren<QLabel *>())
        if (label->text().contains(needle))
            return true;
    return false;
}
}

class MainWindowSettingsTest : public QObject
{
    Q_OBJECT
    QTemporaryDir m_settings;

private slots:
    void initTestCase()
    {
        QVERIFY(m_settings.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        QCoreApplication::setApplicationName(QStringLiteral("20260201_czxmhxt"));
        QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));
        qApp->setStyle(new FluentUI::WidgetStyle);
        FluentUI::applyTheme(false);
    }

    void narrowMaintenanceAndAccessibleNames()
    {
        MainWindow window;
        window.resize(480,360);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        for (const auto *name : {"historyLocalDetector", "historyLocalField", "historyMcuDetector",
                                 "historyMcuField", "comboCanTxInterface", "logText", "textEditLog"}) {
            auto *control=window.findChild<QWidget *>(QLatin1String(name));
            QVERIFY2(control,name);
            auto *accessible=QAccessible::queryAccessibleInterface(control);
            QVERIFY2(accessible && !accessible->text(QAccessible::Name).isEmpty(),name);
        }
        auto *entry=window.findChild<QPushButton *>("maintenanceModbusEntry");
        auto *nav=window.findChild<QListWidget *>("primaryNav");
        auto *toggle=window.findChild<QToolButton *>("navigationToggle");
        auto *shade=window.findChild<QPushButton *>("navigationShade");
        auto *scroll=window.findChild<QScrollArea *>("maintenanceOverviewScroll");
        QVERIFY(entry && nav && toggle && shade && scroll);
        QCOMPARE(entry->accessibleName(), QStringLiteral("设备连接"));
        QCOMPARE(entry->accessibleDescription(), QStringLiteral("运行状态、版本信息"));
        QVERIFY(hasLabelText(*entry, QStringLiteral("设备连接")));
        QVERIFY(hasLabelText(*entry, QStringLiteral("运行状态、版本信息")));
        QVERIFY(!window.findChild<QFocusFrame *>());
        QTRY_COMPARE(nav->verticalScrollBar()->maximum(), 0);
        const QRect entryGeom=entry->geometry();
        entry->setFocus(Qt::TabFocusReason);
        QCoreApplication::processEvents();
        QCOMPARE(entry->geometry(), entryGeom);
        entry->click();
        QTRY_VERIFY(scroll->isVisible());
        QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(),0);
        const int initialWidth=scroll->width();
        toggle->click();
        QTRY_VERIFY(shade->isVisible());
        QTRY_COMPARE(nav->verticalScrollBar()->maximum(), 0);
        QCOMPARE(scroll->width(),initialWidth);
        QCOMPARE(scroll->horizontalScrollBar()->maximum(),0);
        shade->click();
        QTRY_VERIFY(!shade->isVisible());
        auto *back=window.findChild<QPushButton *>("maintenanceModbusBack");
        auto *files=window.findChild<QPushButton *>("maintenanceFilesEntry");
        auto *upload=window.findChild<QPushButton *>("btnSend");
        auto *selectFile=window.findChild<QPushButton *>("btnSelectFile");
        auto *path=window.findChild<QLabel *>("lblFilePath");
        auto *error=window.findChild<QLabel *>("uploadError");
        auto *taskResult=window.findChild<QLabel *>("label_result");
        QVERIFY(back && files && upload && selectFile && path && error && taskResult);
        QCOMPARE(selectFile->text(), QStringLiteral("选择固件"));
        QVERIFY(!upload->property("primary").toBool());
        back->click();
        files->click();
        QVERIFY(path->text().isEmpty());
        upload->click();
        QTRY_VERIFY(error->isVisible());
        QVERIFY(!taskResult->isVisible());
        QTRY_VERIFY(window.rect().contains(error->mapTo(&window,error->rect().bottomRight())));
    }

    void feedbackBelongsToSubmittedAddress()
    {
        MainWindow window;
        window.resize(920,650);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.activateWindow();
        auto *settings=window.findChild<QPushButton *>("settingsNav");
        auto *ip=window.findChild<QLineEdit *>("maintenanceTargetIp");
        auto *save=window.findChild<QPushButton *>("saveMaintenanceTargetIp");
        auto *result=window.findChild<QLabel *>("maintenanceTargetMessage");
        QVERIFY(settings && ip && save && result);
        QTest::mouseClick(settings,Qt::LeftButton);
        const auto enter=[ip](const QString &value) {
            QTest::mouseClick(ip,Qt::LeftButton);
            ip->selectAll();
            QTest::keyClicks(ip,value);
        };
        const auto stored=[] { return WidetempMaintenance::savedAddress().toString(); };
        const auto cleared=[=] {
            return result->isHidden() && result->text().isEmpty() && ip->accessibleDescription().isEmpty()
                && !ip->property("invalid").toBool() && !result->property("tone").isValid();
        };
        enter("192.0.2.11");
        QTest::mouseClick(save,Qt::LeftButton);
        QCOMPARE(stored(),QString("192.0.2.11"));
        QVERIFY(result->isVisible() && result->text().contains("已保存"));
        enter("999.999.999.999");
        QVERIFY(cleared());
        QCOMPARE(stored(),QString("192.0.2.11"));
        QTest::mouseClick(save,Qt::LeftButton);
        QVERIFY(result->isVisible() && ip->property("invalid").toBool());
        QVERIFY(ip->accessibleDescription().contains("IPv4"));
        QTRY_VERIFY(ip->hasFocus());
        QCOMPARE(stored(),QString("192.0.2.11"));
        enter("192.0.2.22");
        QVERIFY(cleared());
        QCOMPARE(stored(),QString("192.0.2.11"));
        save->setFocus(Qt::TabFocusReason);
        QTest::keyClick(save,Qt::Key_Space);
        QCOMPARE(stored(),QString("192.0.2.22"));
        QCOMPARE(result->property("tone").toString(),QString("ok"));
        QVERIFY(result->text().contains("重连") && result->text().contains("读取新设备")
                && result->text().contains("仍用旧目标"));
        ip->clear();
        QVERIFY(cleared());
        QCOMPARE(stored(),QString("192.0.2.22"));
    }

    void pinnedNumbers_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }

    void pinnedNumbers()
    {
        QFETCH(bool,dark);
        MainWindow window;
        window.resize(480,360);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *nav=window.findChild<QListWidget *>("primaryNav");
        auto *rx=window.findChild<canreceiverwidget *>();
        auto *view=window.findChild<QScrollArea *>("canReadings");
        QVERIFY(nav && rx && view);
        QTest::mouseClick(nav->viewport(),Qt::LeftButton,{},nav->visualItemRect(nav->item(3)).center());
        QTRY_COMPARE(nav->currentRow(),3);
        FluentUI::applyTheme(dark);
        QCoreApplication::processEvents();
        auto *bar=view->horizontalScrollBar();
        auto *outer=qobject_cast<QScrollArea *>(rx->parentWidget()->parentWidget());
        QVERIFY(outer);

        CanMonitorSnapshot sample{};
        sample.receivedMask=0xff;
        sample.expiredMask=0;
        sample.commonConfirmed=true;
        sample.sourceIp=QStringLiteral("192.0.2.1");
        for (int i=0;i<8;++i) {
            sample.packet.tempRawByProbe[i]=quint8(128+i*4);
            sample.packet.coRawByProbe[i]=quint8(20+i*5);
            sample.packet.probeFire[i]=i==0;
            sample.packet.probeOffline[i]=i==1;
            sample.packet.probeTempFault[i]=i==2;
            sample.packet.probeSmokeFault[i]=i==3;
            sample.packet.probeCoFault[i]=i==4;
        }

        QVector<bool> currentVisible;
        const auto verifyStop = [&] {
            const QRect viewport=view->viewport()->rect();
            const int count=view->property("visibleColumns").toInt();
            QVERIFY(count>=1 && count<=7);
            QVector<bool> fullyVisible(7,false);
            int visibleColumns=0;
            for (int column=0;column<7;++column) {
                auto *heading=rx->findChild<QLabel *>(QString("canColumnHeading%1").arg(column));
                QVERIFY2(heading,qPrintable(QString::number(column)));
                const QRect headingRect(heading->mapTo(view->viewport(),QPoint(0,0)),heading->size());
                const QRect shown=headingRect.intersected(viewport);
                if (!shown.isEmpty()) {
                    ++visibleColumns;
                    fullyVisible[column]=true;
                    QVERIFY2(headingRect.left()>=viewport.left() && headingRect.right()<=viewport.right(),
                             qPrintable(QStringLiteral("partial heading %1 at %2 / %3, viewport %4")
                                 .arg(column).arg(headingRect.left()).arg(headingRect.right()).arg(viewport.width())));
                }
            }
            QCOMPARE(visibleColumns,count);
            auto *firstHeading=rx->findChild<QLabel *>("canColumnHeading0");
            QVERIFY(firstHeading);
            QCOMPARE(view->viewport()->width(),count*firstHeading->width()+(count-1)*3);
            for (int row=1;row<=8;++row) {
                for (int column=0;column<7;++column) {
                    auto *heading=rx->findChild<QLabel *>(QString("canColumnHeading%1").arg(column));
                    const QRect headingRect(heading->mapTo(view->viewport(),QPoint(0,0)),heading->size());
                    const int cellX=headingRect.left();
                    static const std::array<const char *,7> prefixes={"lblTemp_","lblCO_","lblProbeFire_",
                        "lblProbeOffline_","lblProbeTempFault_","lblProbeSmokeFault_","lblProbeCoFault_"};
                    auto *value=rx->findChild<QLabel *>(QLatin1String(prefixes[static_cast<size_t>(column)])+QString::number(row));
                    QVERIFY(value);
                    const QRect valueRect(value->mapTo(view->viewport(),QPoint(0,0)),value->size());
                    QCOMPARE(valueRect.left(),cellX);
                    QCOMPARE(valueRect.width(),headingRect.width());
                    const QRect valueShown=valueRect.intersected(viewport);
                    if (!valueShown.isEmpty())
                        QVERIFY(valueRect.left()>=viewport.left() && valueRect.right()<=viewport.right());
                }
            }
            currentVisible=fullyVisible;
        };

        QVector<bool> reached(7,false);
        const QList<int> widths={window.minimumWidth(),360,480,620,800,1200};
        for (const int width : widths) {
            window.resize(width,width>=800?780:width<=360?360:435);
            QTest::qWait(20);
            QTRY_COMPARE(outer->horizontalScrollBar()->maximum(),0);
            QTRY_VERIFY(bar->maximum()>0 || width>=800);
            const int stride=view->property("columnStride").toInt();
            QVERIFY(stride>3);
            QCOMPARE(bar->maximum()%stride,0);
            for (bool live : {false,true}) {
                if (live) rx->updateUi(sample);
                else QMetaObject::invokeMethod(rx,"initCanStatusUi",Qt::DirectConnection);
                QCoreApplication::processEvents();
                const int steps=bar->maximum()/stride;
                for (int stop=0;stop<=steps;++stop) {
                    bar->setValue(stop*stride);
                    QCoreApplication::processEvents();
                    QCOMPARE(bar->value(),stop*stride);
                    QCOMPARE(view->verticalScrollBar()->maximum(),0);
                    verifyStop();
                    const auto visible=currentVisible;
                    for (int column=0;column<7;++column)
                        reached[column]=reached.at(column)||visible.at(column);
                }
                const int maxValue=bar->maximum();
                if (maxValue>0) {
                    bar->setValue(stride+stride/3);
                    QTRY_COMPARE(bar->value(),stride);
                    bar->setValue(maxValue-stride/3);
                    QTRY_COMPARE(bar->value(),maxValue);
                    bar->setValue(maxValue/2);
                    QTRY_COMPARE(bar->value()%stride,0);
                }
            }
        }
        for (bool seen : reached) QVERIFY(seen);

        window.resize(480,360);
        QTest::qWait(20);
        QTRY_VERIFY(bar->maximum()>0);
        auto *first=rx->findChild<QLabel *>("canRowNumber1");
        QVERIFY(first);
        const int numberLeft=first->mapTo(rx,QPoint()).x();
        for (bool live : {false,true}) {
            if (live) rx->updateUi(sample);
            for (int stop : {0,bar->maximum()/2,bar->maximum()}) {
                bar->setValue(stop);
                QCoreApplication::processEvents();
                verifyStop();
                for (int n=1;n<=8;++n) {
                    auto *id=rx->findChild<QLabel *>(QString("canRowNumber%1").arg(n));
                    auto *value=rx->findChild<QLabel *>(QString("lblProbeCoFault_%1").arg(n));
                    QVERIFY(id && value);
                    QCOMPARE(id->mapTo(rx,QPoint()).x(),numberLeft);
                    QCOMPARE(id->mapTo(rx,QPoint()).y(),value->mapTo(rx,QPoint()).y());
                    QVERIFY(id->mapTo(rx,QPoint()).x()+id->width()<=view->mapTo(rx,QPoint()).x());
                    if (stop==bar->maximum())
                        QVERIFY(view->viewport()->rect().contains(value->mapTo(view->viewport(),value->rect().center())));
                }
            }
        }
        view->setFocus(Qt::TabFocusReason);
        bar->setValue(0);
        QTest::keyClick(view,Qt::Key_Right);
        QCOMPARE(bar->value(),view->property("columnStride").toInt());
        QTest::keyClick(view,Qt::Key_Left);
        QCOMPARE(bar->value(),0);
        auto *last=rx->findChild<QLabel *>("lblProbeCoFault_8");
        QVERIFY(last);
        bar->setValue(bar->maximum());
        QCoreApplication::processEvents();
        QVERIFY(view->viewport()->rect().contains(last->mapTo(view->viewport(),last->rect().center())));
        window.resize(window.minimumWidth(),360);
        QTest::qWait(20);
        QTRY_COMPARE(outer->horizontalScrollBar()->maximum(),0);
        window.resize(1200,780);
        QTest::qWait(20);
        QTRY_COMPARE(bar->maximum(),0);
        verifyStop();
        FluentUI::applyTheme(false);
    }

    void closedCombosIgnoreWheelAndKeepExplicitInput()
    {
        MainWindow window;
        window.resize(1200,780);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *nav=window.findChild<QListWidget *>("primaryNav");
        auto *modbusEntry=window.findChild<QPushButton *>("maintenanceModbusEntry");
        auto *modbusBack=window.findChild<QPushButton *>("maintenanceModbusBack");
        QVERIFY(nav && modbusEntry && modbusBack);
        nav->setCurrentRow(0);
        modbusEntry->click();
        auto *detector=window.findChild<QComboBox *>("modbusTrendDetector");
        auto *field=window.findChild<QComboBox *>("modbusTrendField");
        QVERIFY(detector && field);
        detector->setCurrentIndex(0);
        field->setCurrentIndex(0);
        QSignalBlocker detectorBlocker(detector);
        QSignalBlocker fieldBlocker(field);
        const auto beforeDetector=detector->currentIndex();
        const auto beforeField=field->currentIndex();
        QTest::mouseMove(detector,QPoint(detector->width()/2,detector->height()/2));
        QWheelEvent wheel(detector->rect().center(),detector->mapToGlobal(detector->rect().center()),
                         QPoint(0,-120),QPoint(0,-120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(detector,&wheel);
        QCOMPARE(detector->currentIndex(),beforeDetector);
        QCOMPARE(field->currentIndex(),beforeField);
        detector->setFocus(Qt::TabFocusReason);
        QTest::keyClick(detector,Qt::Key_Down);
        QCOMPARE(detector->currentIndex(),1);
        QTest::keyClick(detector,Qt::Key_Up);
        QCOMPARE(detector->currentIndex(),0);
        field->setFocus(Qt::TabFocusReason);
        QTest::keyClick(field,Qt::Key_Down);
        QCOMPARE(field->currentIndex(),1);
        QTest::keyClick(field,Qt::Key_Up);
        QCOMPARE(field->currentIndex(),0);
        modbusBack->click();
    }

    void settingsTabFollowsVisibleOrder()
    {
        LocalNetworkSettings initial;
        initial.canRxAddress=QStringLiteral("192.0.2.11");
        initial.canRxPort=19001;
        initial.canTxAddress=QStringLiteral("192.0.2.12");
        initial.canTxPort=19002;
        initial.canTxBindAddress.clear();
        initial.canTimeoutSec=19;
        QVERIFY(ConfigManager::saveNetworkSettings(initial).isEmpty());
        ConfigManager::instance()->loadSettings();
        MainWindow window;
        window.resize(920,650);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QPushButton *>("settingsNav")->click();
        auto *rxIp=window.findChild<QLineEdit *>("localCanRxIp");
        auto *rxPort=window.findChild<QLineEdit *>("localCanRxPort");
        auto *txIp=window.findChild<QLineEdit *>("localCanTxIp");
        auto *txPort=window.findChild<QLineEdit *>("localCanTxPort");
        auto *timeoutEdit=window.findChild<QLineEdit *>("localCanTimeout");
        auto *nic=window.findChild<QComboBox *>("localCanTxInterface");
        QVERIFY(rxIp && rxPort && txIp && txPort && timeoutEdit && nic);
        rxIp->setFocus(Qt::TabFocusReason);
        QStringList actual;
        QWidget *cursor=rxIp;
        for (int i=0;i<14 && cursor;++i) {
            actual.append(cursor->objectName().isEmpty() ? QString::fromLatin1(cursor->metaObject()->className()) : cursor->objectName());
            QTest::keyClick(cursor,Qt::Key_Tab);
            cursor=window.focusWidget();
        }
        qInfo() << "Tab chain" << actual;
        const QStringList expected{
            QStringLiteral("localCanRxIp"),
            QStringLiteral("localCanRxPort"),
            QStringLiteral("localCanRxPortDecrease"),
            QStringLiteral("localCanRxPortIncrease"),
            QStringLiteral("localCanTxIp"),
            QStringLiteral("localCanTxPort"),
            QStringLiteral("localCanTxPortDecrease"),
            QStringLiteral("localCanTxPortIncrease"),
            QStringLiteral("localCanTxInterface"),
            QStringLiteral("localCanTimeout"),
            QStringLiteral("localCanTimeoutDecrease"),
            QStringLiteral("localCanTimeoutIncrease"),
            QStringLiteral("saveLocalNetworkSettings")
        };
        QCOMPARE(actual.mid(0, expected.size()), expected);
        QCOMPARE(ConfigManager::savedNetworkSettings().canRxPort,19001);
        QCOMPARE(ConfigManager::savedNetworkSettings().canTxPort,19002);
        nic->setFocus(Qt::TabFocusReason);
        QTest::keyClick(nic,Qt::Key_Down);
        QCOMPARE(ConfigManager::savedNetworkSettings().canTxBindAddress,QString());
    }

    void railFocusDoesNotSelectUntilActivated()
    {
        MainWindow window;
        window.resize(1200,780);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *pages=window.findChild<QTabWidget *>("workbenchPages");
        auto *nav=window.findChild<QListWidget *>("primaryNav");
        auto *gear=window.findChild<QPushButton *>("settingsNav");
        auto *rx=window.findChild<canreceiverwidget *>();
        QVERIFY(pages && nav && gear && rx);
        QTest::mouseClick(nav->viewport(),Qt::LeftButton,{},nav->visualItemRect(nav->item(3)).center());
        QTRY_COMPARE(pages->currentIndex(),3);
        gear->click();
        QTRY_COMPARE(pages->currentIndex(),pages->count()-1);
        nav->setCurrentRow(0);
        QCoreApplication::processEvents();
        QCOMPARE(pages->currentIndex(),pages->count()-1);
        nav->setFocus(Qt::TabFocusReason);
        QTest::keyClick(nav,Qt::Key_Down);
        QCoreApplication::processEvents();
        QCOMPARE(pages->currentIndex(),pages->count()-1);
        QTest::keyClick(nav,Qt::Key_Return);
        QTRY_COMPARE(pages->currentIndex(),nav->currentRow());
        QCOMPARE(nav->currentRow(),1);
        gear->click();
        QTRY_COMPARE(pages->currentIndex(),pages->count()-1);
        window.resize(480,360);
        auto *toggle=window.findChild<QToolButton *>("navigationToggle");
        QVERIFY(toggle);
        toggle->setFocus(Qt::TabFocusReason);
        QTest::keyClick(toggle,Qt::Key_Space);
        auto *shade=window.findChild<QPushButton *>("navigationShade");
        QVERIFY(shade);
        QTRY_VERIFY(shade->isVisible());
        nav->setFocus(Qt::TabFocusReason);
        QTest::keyClick(nav,Qt::Key_Down);
        QCoreApplication::processEvents();
        QCOMPARE(pages->currentIndex(),pages->count()-1);
        QTest::keyClick(nav,Qt::Key_Return);
        QTRY_COMPARE(pages->currentIndex(),nav->currentRow());
        QVERIFY(!shade->isVisible());
        window.resize(1200,780);
    }

    void settingsCombosPersistLocalChoices()
    {
        QVERIFY(LocalPreferences::saveThemeChoice(0));
        LocalNetworkSettings initial;
        initial.canRxPort = 19001;
        initial.canTxPort = 19002;
        initial.canTimeoutSec = 19;
        initial.canRxAddress = QStringLiteral("192.0.2.11");
        initial.canTxAddress = QStringLiteral("192.0.2.12");
        initial.canTxBindAddress = QStringLiteral("192.0.2.254");
        QVERIFY(ConfigManager::saveNetworkSettings(initial).isEmpty());
        ConfigManager::instance()->loadSettings();

        MainWindow window;
        window.resize(1180, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        auto *settingsNav = window.findChild<QPushButton *>(QStringLiteral("settingsNav"));
        auto *canTxInterface = window.findChild<QComboBox *>(QStringLiteral("localCanTxInterface"));
        auto *saveNetwork = window.findChild<QPushButton *>(QStringLiteral("saveLocalNetworkSettings"));
        auto *theme = window.findChild<QComboBox *>(QStringLiteral("workbenchTheme"));
        QVERIFY(settingsNav && canTxInterface && saveNetwork && theme);
        settingsNav->click();
        QTRY_VERIFY(theme->isVisible());
        QVERIFY(canTxInterface->isVisible());
        QVERIFY(saveNetwork->isVisible());
        QVERIFY(hasLabelText(window, QStringLiteral("设置")));
        QVERIFY(!hasLabelText(window, QStringLiteral("仅保存在本机，不写入控制器。")));
        for (auto *label : window.findChildren<QLabel *>()) {
            if (label->buddy() == theme)
                QVERIFY2(qAbs(label->mapTo(&window, label->rect().center()).y()
                              - theme->mapTo(&window, theme->rect().center()).y()) <= 1,
                         qPrintable(QStringLiteral("theme row misaligned: labelY=%1 comboY=%2")
                             .arg(label->mapTo(&window, label->rect().center()).y())
                             .arg(theme->mapTo(&window, theme->rect().center()).y())));
        }

        // Saved-but-unavailable NIC remains selected and is saved back unchanged.
        QCOMPARE(canTxInterface->currentData().toString(), QStringLiteral("192.0.2.254"));
        QVERIFY(canTxInterface->currentText().contains(QStringLiteral("当前未检测到")));
        QVERIFY(canTxInterface->findText(QStringLiteral("自动（系统默认路由）")) >= 0);
        for (const auto &option : NetworkManager::availableIpv4Interfaces())
            QVERIFY2(canTxInterface->findData(option.address) >= 0, qPrintable(option.address));
        saveNetwork->click();
        QCOMPARE(ConfigManager::savedNetworkSettings().canTxBindAddress,
                 QStringLiteral("192.0.2.254"));
        QTRY_VERIFY(hasLabelText(window, QStringLiteral("已保存。重启上位机后生效")));

        // Switching to automatic mode clears the persisted bind address.
        canTxInterface->setCurrentIndex(0);
        saveNetwork->click();
        QVERIFY(ConfigManager::savedNetworkSettings().canTxBindAddress.isEmpty());
        QTRY_VERIFY(hasLabelText(window, QStringLiteral("已保存。重启上位机后生效")));

        // Theme combo uses the settings page choices and persists selection.
        QCOMPARE(theme->count(), 3);
        QCOMPARE(theme->itemText(0), QStringLiteral("浅色"));
        QCOMPARE(theme->itemText(1), QStringLiteral("深色"));
        QCOMPARE(theme->itemText(2), QStringLiteral("跟随系统"));
        QCOMPARE(theme->currentIndex(), 0);
        theme->setCurrentIndex(1);
        QTRY_COMPARE(LocalPreferences::themeChoice(), 1);
        theme->setCurrentIndex(0);
        QTRY_COMPARE(LocalPreferences::themeChoice(), 0);

        // Detector unit combos toggle custom labels and save through the UI.
        namespace Readout = DetectorReadoutStyle;
        const std::array<QString, 3> ids{QStringLiteral("Temperature"), QStringLiteral("Smoke"),
                                         QStringLiteral("Co")};
        for (int i = 0; i < Readout::Count; ++i) {
            const auto metric = static_cast<Readout::Metric>(i);
            auto *combo = window.findChild<QComboBox *>(
                QStringLiteral("detectorUnitChoice") + ids[static_cast<size_t>(i)]);
            auto *custom = window.findChild<QLineEdit *>(
                QStringLiteral("detectorUnitCustom") + ids[static_cast<size_t>(i)]);
            QVERIFY2(combo && custom, qPrintable(ids[static_cast<size_t>(i)]));
            QVERIFY2(combo->width() <= 260, qPrintable(QStringLiteral("%1 width=%2").arg(ids[static_cast<size_t>(i)]).arg(combo->width())));
            for (auto *label : window.findChildren<QLabel *>()) {
                if (label->buddy() == combo)
                    QVERIFY2(qAbs(label->mapTo(&window, label->rect().center()).y()
                                  - combo->mapTo(&window, combo->rect().center()).y()) <= 1,
                             qPrintable(QStringLiteral("%1 row misaligned").arg(ids[static_cast<size_t>(i)])));
            }
            QCOMPARE(combo->count(), Readout::presets(metric).size() + 1);
            QCOMPARE(combo->itemText(combo->count() - 1), QStringLiteral("自定义标签"));
        }
        auto *tempCombo = window.findChild<QComboBox *>(QStringLiteral("detectorUnitChoiceTemperature"));
        auto *tempCustom = window.findChild<QLineEdit *>(QStringLiteral("detectorUnitCustomTemperature"));
        auto *saveUnits = window.findChild<QPushButton *>(QStringLiteral("saveDetectorUnits"));
        QVERIFY(tempCombo && tempCustom && saveUnits);
        QVERIFY(!tempCustom->isVisible());
        tempCombo->setCurrentIndex(tempCombo->count() - 1);
        QVERIFY(tempCustom->isVisible());
        tempCustom->setText(QStringLiteral("测试单位"));
        saveUnits->click();
        QTRY_VERIFY(hasLabelText(window, QStringLiteral("已保存。仅标签更新，数值不变")));
        const auto savedUnits = Readout::saved();
        QCOMPARE(savedUnits[Readout::Temperature].selection, int(Readout::presets(Readout::Temperature).size()));
        QCOMPARE(savedUnits[Readout::Temperature].custom, QStringLiteral("测试单位"));
        tempCombo->setCurrentIndex(0);
        QVERIFY(!tempCustom->isVisible());
    }
};

QTEST_MAIN(MainWindowSettingsTest)
#include "mainwindow_settings_test.moc"
