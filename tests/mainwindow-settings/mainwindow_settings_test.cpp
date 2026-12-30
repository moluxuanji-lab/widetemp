// SPDX-License-Identifier: GPL-3.0-or-later
#include "configmanager.h"
#include "detectorreadoutstyle.h"
#include "fluentui.h"
#include "fluentmotion.h"
#include "localpreferences.h"
#include "mainwindow.h"
#include "maintenanceendpoint.h"
#include "modbusuptimewidget.h"
#include "canreceiverwidget.h"
#include "terminalconsole.h"
#include "terminalwidget.h"
#include <QTabBar>
#include <QTcpServer>
#include <QTcpSocket>
#include <QStackedWidget>

#include <QComboBox>
#include <QFocusFrame>
#include <QHash>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QAccessible>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QTextEdit>
#include <array>
#include <QTemporaryDir>
#include <QtTest>
#include <QTabWidget>
#include <QToolButton>
#include <QListWidget>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <QScopeGuard>
#endif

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

    void init()
    {
        const auto path = m_settings.filePath(QString::fromLatin1(QTest::currentTestFunction())
                                              + QString::fromLatin1(QTest::currentDataTag()));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, path);
        FluentUI::applyTheme(false);
    }

    void canRowsFollowLiveCount()
    {
        MainWindow window;
        auto *rx = window.findChild<canreceiverwidget *>();
        auto *monitor = window.findChild<ModbusUptimeWidget *>();
        QVERIFY(rx && monitor);
        auto *third = rx->findChild<QLabel *>("canRowNumber3");
        auto *last = rx->findChild<QLabel *>("lblTemp_8");
        QVERIFY(third && last);
        emit monitor->detectorCountChanged(2);
        QVERIFY(third->isHidden() && last->isHidden());
        CanMonitorSnapshot sample;
        sample.receivedMask = 0xff;
        sample.packet.probeFire[7] = true;
        rx->updateUi(sample);
        QVERIFY(!last->isHidden());
        sample.packet.probeFire[7] = false;
        rx->updateUi(sample);
        QVERIFY(last->isHidden());
        emit monitor->detectorCountChanged(0);
        QVERIFY(!third->isHidden() && !last->isHidden());
    }

    void maintenanceAndSettingsLabels()
    {
        QCOMPARE(LocalPreferences::themeChoice(), 2);
        MainWindow window;
        auto *theme = window.findChild<QComboBox *>(QStringLiteral("workbenchTheme"));
        QVERIFY(theme);
        QCOMPARE(theme->currentIndex(), 2);
        QCOMPARE(theme->currentText(), QStringLiteral("跟随系统"));
        QVERIFY(hasLabelText(window, QStringLiteral("设备维护")));
        QVERIFY(!hasLabelText(window, QStringLiteral("不改控制器或网卡")));
        QVERIFY(!hasLabelText(window, QStringLiteral("Modbus 显示 ")));
        QVERIFY(!hasLabelText(window, QStringLiteral("仅改标签，不换算数值")));
        auto *type = window.findChild<QComboBox *>("cmbProgramType");
        QVERIFY(type);
        QCOMPARE(type->itemText(type->findData(QStringLiteral("download"))), QStringLiteral("应用程序"));
        QCOMPARE(type->itemText(type->findData(QStringLiteral("factory"))), QStringLiteral("出厂备份"));
        QVERIFY(type->maximumWidth() <= 260);
        auto *settingsNav = window.findChild<QPushButton *>(QStringLiteral("settingsNav"));
        QVERIFY(settingsNav);
        QCOMPARE(settingsNav->accessibleName(), QStringLiteral("设置"));
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("canGatewayError")) != nullptr);

        auto *maintenanceStack = window.findChild<QStackedWidget *>(QStringLiteral("maintenanceStack"));
        auto *flasherEntry = window.findChild<QPushButton *>(QStringLiteral("maintenanceFlasherEntry"));
        auto *flasherPage = window.findChild<QWidget *>(QStringLiteral("maintenanceFlasherPage"));
        auto *flasherBack = window.findChild<QPushButton *>(QStringLiteral("maintenanceFlasherBack"));
        QVERIFY(maintenanceStack && flasherEntry && flasherPage && flasherBack);
        QCOMPARE(flasherEntry->accessibleName(), QStringLiteral("程序烧录"));
        flasherEntry->click();
        QCOMPARE(maintenanceStack->currentWidget(), flasherPage);
        flasherBack->click();
        QVERIFY(maintenanceStack->currentWidget() != flasherPage);
    }

    void menuAndSubmenuIconsAreDistinct()
    {
        MainWindow window;
        auto *nav = window.findChild<QListWidget *>(QStringLiteral("primaryNav"));
        auto *gear = window.findChild<QPushButton *>(QStringLiteral("settingsNav"));
        QVERIFY(nav && gear);
        QCOMPARE(nav->count(), 2);
        for (int row = 0; row < nav->count(); ++row)
            QVERIFY(!nav->item(row)->icon().isNull());

        QHash<QString, int> iconIds;
        iconIds.insert(QStringLiteral("设备维护"), nav->item(0)->data(Qt::UserRole).toInt());
        iconIds.insert(QStringLiteral("CAN 通信"), nav->item(1)->data(Qt::UserRole).toInt());
        for (const auto &id : QStringList{
                 QStringLiteral("canGateway"), QStringLiteral("canReceive"), QStringLiteral("canSend"),
                 QStringLiteral("canEncode"), QStringLiteral("maintenanceModbus"),
                 QStringLiteral("maintenanceFiles"), QStringLiteral("maintenanceFlasher"),
                 QStringLiteral("maintenanceTerminal")}) {
            auto *icon = window.findChild<QLabel *>(id + QStringLiteral("Icon"));
            QVERIFY2(icon, qPrintable(id));
            QVERIFY(!icon->pixmap().isNull());
            QVERIFY(icon->property("maintenanceIcon").isValid());
            iconIds.insert(id, icon->property("maintenanceIcon").toInt());
        }

        QCOMPARE(iconIds.value(QStringLiteral("设备维护")), int(FluentUI::IconMaintenance));
        QCOMPARE(iconIds.value(QStringLiteral("CAN 通信")), int(FluentUI::IconCanCommunication));
        QCOMPARE(iconIds.value(QStringLiteral("canGateway")), int(FluentUI::IconCanGateway));
        QCOMPARE(iconIds.value(QStringLiteral("canReceive")), int(FluentUI::IconCanReceive));
        QCOMPARE(iconIds.value(QStringLiteral("canSend")), int(FluentUI::IconCanSend));
        QCOMPARE(iconIds.value(QStringLiteral("canEncode")), int(FluentUI::IconDetectorEncoding));
        QCOMPARE(iconIds.value(QStringLiteral("maintenanceModbus")),
                 int(FluentUI::IconDeviceConnection));
        QCOMPARE(iconIds.value(QStringLiteral("maintenanceFiles")), int(FluentUI::IconFileTransfer));
        QCOMPARE(iconIds.value(QStringLiteral("maintenanceFlasher")), int(FluentUI::IconFlasher));
        QCOMPARE(iconIds.value(QStringLiteral("maintenanceTerminal")), int(FluentUI::IconTerminal));

        const QSet<int> uniqueIds(iconIds.cbegin(), iconIds.cend());
        QCOMPARE(uniqueIds.size(), iconIds.size());
        QSet<int> checkIds = uniqueIds;
        checkIds.insert(int(FluentUI::IconMenu));
        checkIds.insert(int(FluentUI::IconBack));
        QCOMPARE(checkIds.size(), iconIds.size() + 2);
        const QColor iconColor(QStringLiteral("#2563eb"));
        QHash<int, QImage> rendered;
        for (const int id : checkIds) {
            const QIcon icon = FluentUI::pageIcon(id, iconColor);
            QVERIFY(!icon.isNull());
            const QImage image = icon.pixmap(24, 24).toImage();
            QVERIFY(!image.isNull());
            bool hasInk = false;
            for (int y = 0; y < image.height() && !hasInk; ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    if (qAlpha(image.pixel(x, y)) != 0) {
                        hasInk = true;
                        break;
                    }
                }
            }
            QVERIFY2(hasInk, qPrintable(QStringLiteral("Icon %1 is blank").arg(id)));
            for (auto it = rendered.cbegin(); it != rendered.cend(); ++it)
                QVERIFY2(image != it.value(), qPrintable(QStringLiteral("Icons %1 and %2 are identical")
                                                          .arg(id).arg(it.key())));
            rendered.insert(id, image);
        }
        const QIcon sameColorGear = FluentUI::gear(iconColor);
        QVERIFY(!sameColorGear.isNull());
        const QImage gearImage = sameColorGear.pixmap(24, 24).toImage();
        for (const QImage &image : rendered)
            QVERIFY(image != gearImage);
    }

    void terminalNavigationAndSerial()
    {
        MainWindow window;
        window.resize(1120, 760);
        window.show();
        auto *entry = window.findChild<QPushButton *>("maintenanceTerminalEntry");
        auto *back = window.findChild<QPushButton *>("maintenanceTerminalBack");
        auto *terminal = window.findChild<TerminalWidget *>();
        QVERIFY(entry && back && terminal);
        QCOMPARE(entry->accessibleName(), tr("终端调试"));
        entry->click();
        QVERIFY(terminal->isVisible());
        auto *port = terminal->findChild<QComboBox *>("terminalPort");
        auto *baud = terminal->findChild<QComboBox *>("terminalBaud");
        auto *action = terminal->findChild<QPushButton *>("terminalConnect");
        auto *error = terminal->findChild<QLabel *>("terminalError");
        QVERIFY(port && baud && action && error);
        QCOMPARE(baud->currentData().toInt(), 115200);
        window.resize(480, 560);
        QTRY_VERIFY(terminal->visibleRegion().contains(action->mapTo(terminal, action->rect().center())));
        auto *more = terminal->findChild<QPushButton *>("terminalMore");
        auto *mode = terminal->findChild<QTabBar *>("terminalMode");
        auto *host = terminal->findChild<QLineEdit *>("terminalHost");
        QVERIFY(more && mode && host);
        more->click();
        QVERIFY(hasLabelText(*terminal, tr("停止位")));
        QTRY_VERIFY(terminal->width() <= terminal->parentWidget()->width());
        mode->setCurrentIndex(1);
        QVERIFY(host->isVisible() && !port->isVisible());
        QVERIFY(!hasLabelText(*terminal, tr("明文传输")));
        for (auto *label : terminal->findChildren<QLabel *>())
            if (label->text() == tr("停止位")) QVERIFY(!label->isVisible());
        mode->setCurrentIndex(0);
        QVERIFY(more->isChecked() && port->isVisible());
        more->click();
        port->clear();
        QVERIFY(!action->isEnabled());
        port->addItem("Missing", "WidetempMissingPort");
        port->setCurrentIndex(0);
        action->click();
        QVERIFY(error->isVisible());
        QVERIFY(baud->isEnabled());
        QVERIFY(!terminal->findChild<QPushButton *>("terminalSend")->isEnabled());
        back->click();
        QVERIFY(entry->isVisible());
    }

    void telnetProtocol()
    {
        TelnetCodec codec;
        QByteArray text, replies;
        const auto data = QByteArray::fromHex(
            "fffb01 fffb01 fffb03 fffd03 fffd18 fffb20 61 fffa18 01 ffff 02 fff0 62 ffff 0d00 63");
        for (char byte : data) {
            const auto input = codec.receive(QByteArray(1, byte));
            text += input.text;
            replies += input.reply;
        }
        QCOMPARE(replies, QByteArray::fromHex("fffd01 fffd03 fffb03 fffc18 fffe20"));
        QCOMPARE(text, QByteArray::fromHex("6162ff0d63"));
        QCOMPARE(TelnetCodec::encode(text), QByteArray::fromHex("6162ffff0d0063"));
        QCOMPARE(codec.receive(QByteArray::fromHex("fffc01 fffc01 fffb01")).reply,
                 QByteArray::fromHex("fffe01 fffd01"));
    }

    void terminalDisplay()
    {
        TerminalConsole console(nullptr);
        auto text = QStringLiteral("设备").toUtf8();
        console.display(text.left(1));
        console.display(text.mid(1) + "\r\nmsh />foo\b \b");
        console.display("d\x1b[");
        console.display("32m!\x1b[0m");
        QCOMPARE(console.toPlainText(), QStringLiteral("设备\nmsh />fod!"));
        console.display("\x1b[2K\rmsh />help");
        QCOMPARE(console.toPlainText(), QStringLiteral("设备\nmsh />help"));
        console.display("\r\n10%\r90%\n");
        QVERIFY(console.toPlainText().endsWith("90%\n"));
        console.resetScreen();
        console.display(QByteArray(5100, '\n'));
        QCOMPARE(console.blockCount(), 5000);
    }

    void telnetLoopback()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QVERIFY(WidetempMaintenance::saveAddress("127.0.0.1").isEmpty());
        MainWindow window;
        window.resize(1120, 760);
        window.show();
        window.findChild<QPushButton *>("maintenanceTerminalEntry")->click();
        auto *terminal = window.findChild<TerminalWidget *>();
        auto *mode = terminal->findChild<QTabBar *>("terminalMode");
        auto *host = terminal->findChild<QLineEdit *>("terminalHost");
        auto *port = terminal->findChild<QSpinBox *>("terminalTcpPort");
        auto *action = terminal->findChild<QPushButton *>("terminalConnect");
        auto *send = terminal->findChild<QPushButton *>("terminalSend");
        auto *cmd = terminal->findChild<QLineEdit *>("terminalCommand");
        auto *console = terminal->findChild<TerminalConsole *>();
        QVERIFY(mode && host && port && action && send && cmd && console);
        mode->setCurrentIndex(1);
        QCOMPARE(host->text(), "127.0.0.1");
        QCOMPARE(port->value(), 23);
        port->setValue(server.serverPort());
        action->click();
        QVERIFY(!mode->isTabEnabled(0));
        QTRY_VERIFY(server.hasPendingConnections() && send->isEnabled());
        auto *peer = server.nextPendingConnection();
        peer->write(QByteArray::fromHex("fffb01") + "\x1b[32mRT-Thread\x1b[0m\r\nmsh />");
        QTRY_COMPARE(peer->bytesAvailable(), 3);
        QCOMPARE(peer->readAll(), QByteArray::fromHex("fffd01"));
        QTRY_COMPARE(console->toPlainText(), "RT-Thread\nmsh />");
        QVERIFY(!mode->usesScrollButtons());
        cmd->setText("version");
        QTest::keyClick(cmd, Qt::Key_Return);
        QTest::keyClick(console, Qt::Key_Up);
        QTest::keyClick(console, Qt::Key_Tab);
        QTest::keyClick(console, Qt::Key_C, Qt::ControlModifier);
        QTest::keyClick(console, Qt::Key_Return);
        const QByteArray expected("version\r\n\x1b[A\t\x03\r\n");
        QTRY_COMPARE(peer->bytesAvailable(), expected.size());
        QCOMPARE(peer->readAll(), expected);
        peer->disconnectFromHost();
        QTRY_VERIFY(host->isEnabled() && !send->isEnabled() && mode->isTabEnabled(0));
        action->click();
        QTRY_VERIFY(server.hasPendingConnections() && send->isEnabled());
        peer = server.nextPendingConnection();
        QVERIFY(console->toPlainText().isEmpty());
        QVERIFY(WidetempMaintenance::saveAddress("192.0.2.2").isEmpty());
        terminal->refreshMaintenanceTarget();
        QTRY_COMPARE(peer->state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(host->text(), "192.0.2.2");
        QVERIFY(!send->isEnabled());
        host->setText("127.0.0.1");
        action->click();
        action->click();
        QVERIFY(host->isEnabled() && !send->isEnabled());
        QVERIFY(WidetempMaintenance::saveAddress("192.0.2.3").isEmpty());
        terminal->refreshMaintenanceTarget();
        QCOMPARE(host->text(), "127.0.0.1");
    }

    void responsiveWorkbench_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }

    void responsiveWorkbench()
    {
        QFETCH(bool, dark);
        MainWindow window;
        window.resize(1200, 780);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        auto *themeCombo = window.findChild<QComboBox *>("workbenchTheme");
        auto *navToggle = window.findChild<QToolButton *>("navigationToggle");
        auto *settingsNavBtn = window.findChild<QPushButton *>("settingsNav");
        QVERIFY(themeCombo && navToggle && settingsNavBtn);
        themeCombo->setCurrentIndex(0);
        QCoreApplication::processEvents();
        const QImage toggleLight = navToggle->icon().pixmap(16, 16).toImage();
        const QImage gearLight = settingsNavBtn->icon().pixmap(16, 16).toImage();
        themeCombo->setCurrentIndex(1);
        QCoreApplication::processEvents();
        const QImage toggleDark = navToggle->icon().pixmap(16, 16).toImage();
        const QImage gearDark = settingsNavBtn->icon().pixmap(16, 16).toImage();
        QVERIFY2(toggleLight != toggleDark, "navigationToggle icon did not refresh across light/dark");
        QVERIFY2(gearLight != gearDark, "settingsNav icon did not refresh across light/dark");
        themeCombo->setCurrentIndex(dark ? 1 : 0);
        QTRY_VERIFY(!window.findChild<QWidget *>("fluentCrossfadeOverlay"));
        QCoreApplication::processEvents();
        const QImage themeShot = window.grab().toImage();
        const QColor bgPx = themeShot.pixelColor(qRound(10 * window.devicePixelRatioF()),
                                                 qRound(10 * window.devicePixelRatioF()));
        const int bgLuma = qGray(bgPx.rgb());
        QVERIFY2(dark ? bgLuma < 80 : bgLuma > 200,
                 qPrintable(QStringLiteral("theme=%1 bgPx=%2 luma=%3").arg(dark).arg(bgPx.name()).arg(bgLuma)));
        auto *devices = window.findChild<QPushButton *>("maintenanceModbusEntry");
        auto *files = window.findChild<QPushButton *>("maintenanceFilesEntry");
        auto *flash = window.findChild<QPushButton *>("maintenanceFlasherEntry");
        auto *back = window.findChild<QPushButton *>("maintenanceFlasherBack");
        auto *flashPage = window.findChild<QWidget *>("maintenanceFlasherPage");
        QVERIFY(devices && files && flash && back && flashPage);
        QTRY_COMPARE(devices->y(), files->y());
        QVERIFY(devices->geometry().right() < files->x());
        window.resize(365, 480);
        QTRY_VERIFY(devices->geometry().bottom() < files->y());
        QCOMPARE(devices->x(), files->x());
        QTest::mouseClick(flash, Qt::LeftButton);
        QTRY_VERIFY(back->hasFocus());
        QVERIFY(!back->property("keyboardFocus").toBool());
        QTest::mouseClick(back, Qt::LeftButton);
        QTRY_VERIFY(flash->hasFocus());
        QTest::keyClick(flash, Qt::Key_Space);
        QTRY_VERIFY(back->hasFocus());
        QVERIFY(back->property("keyboardFocus").toBool());
        auto *viewport = flashPage->findChild<QScrollArea *>();
        auto *file = flashPage->findChild<QLabel *>("jlinkBootFileLabel");
        auto *pick = flashPage->findChild<QPushButton *>("jlinkBootPickButton");
        auto *go = flashPage->findChild<QPushButton *>("jlinkGoButton");
        QVERIFY(viewport && file && pick && go);
        QTRY_VERIFY(!window.findChild<QWidget *>("fluentTransitionOverlay"));
        QTRY_VERIFY(pick->isEnabled());
        QTRY_COMPARE(viewport->horizontalScrollBar()->maximum(), 0);
        QTRY_VERIFY2([&] {
            viewport->ensureWidgetVisible(file, 0, 12);
            QCoreApplication::processEvents();
            return !file->visibleRegion().isEmpty()
                && viewport->viewport()->rect().contains(
                       QRect(file->mapTo(viewport->viewport(), QPoint()), file->size()));
        }(),
                     qPrintable(QStringLiteral("file=%1 mapped=%2 vis=%3 vp=%4 vbar=%5/%6")
                                    .arg(QDebug::toString(file->geometry()),
                                         QDebug::toString(QRect(file->mapTo(viewport->viewport(), QPoint()), file->size())),
                                         QDebug::toString(file->visibleRegion().boundingRect()),
                                         QDebug::toString(viewport->viewport()->rect()))
                                    .arg(viewport->verticalScrollBar()->value())
                                    .arg(viewport->verticalScrollBar()->maximum())));
        QTRY_VERIFY(file->width() >= file->fontMetrics().horizontalAdvance(file->text()));
        QTRY_VERIFY([&] {
            viewport->ensureWidgetVisible(go, 0, 12);
            QCoreApplication::processEvents();
            return viewport->viewport()->rect().contains(QRect(go->mapTo(viewport->viewport(), QPoint()), go->size()));
        }());
        QVERIFY(file->mapTo(flashPage, file->rect().bottomLeft()).y() < pick->mapTo(flashPage, QPoint()).y());
        back->clearFocus();
        QTRY_VERIFY(!back->hasFocus());
        QCoreApplication::processEvents();
        const QImage backBefore = back->icon().pixmap(16, 16).toImage();
        back->setFocus(Qt::TabFocusReason);
        QTRY_VERIFY(back->hasFocus());
        QCoreApplication::processEvents();
        QVERIFY(back->property("keyboardFocus").toBool());
        QVERIFY2(back->icon().pixmap(16, 16).toImage() != backBefore,
                 "BackButton icon did not update to match keyboard focus ink");
        back->click();
        QTRY_COMPARE(window.focusWidget(), flash);
        devices->click();
        auto *target = window.findChild<QLabel *>("modbusMaintenanceTarget");
        auto *connection = window.findChild<QScrollArea *>("maintenanceOverviewScroll");
        QVERIFY(target && connection);
        target->setText("192.168.123.100:502");
        QTRY_VERIFY(target->contentsRect().width() >= target->fontMetrics().horizontalAdvance(target->text()));
        QCOMPARE(connection->horizontalScrollBar()->maximum(), 0);
        window.findChild<QPushButton *>("maintenanceModbusBack")->click();

        auto *terminal = window.findChild<QPushButton *>("maintenanceTerminalEntry");
        auto *modes = window.findChild<QTabBar *>("terminalMode");
        auto *form = window.findChild<QWidget *>("terminalSettings");
        auto *termHost = window.findChild<QLineEdit *>("terminalHost");
        auto *termPort = window.findChild<QSpinBox *>("terminalTcpPort");
        QVERIFY(terminal && modes && form && termHost && termPort);
        terminal->click();
        QTRY_VERIFY(form->isVisible());
        QCoreApplication::processEvents();
        const int serialHeight = form->height();
        modes->setCurrentIndex(1);
        QTRY_VERIFY(termHost->isVisible() && termPort->isVisible());
        QVERIFY(termHost->height() > 0 && termPort->height() > 0);
        QTRY_VERIFY(form->height() < serialHeight);

        window.resize(1200, 780);
        window.findChild<QTabWidget *>("workbenchPages")->setCurrentIndex(1);
        window.findChild<QPushButton *>("canReceiveEntry")->click();
        auto *last = window.findChild<QLabel *>("lblTemp_8");
        auto *receivePage = window.findChild<QWidget *>("canReceivePage");
        QVERIFY(last && receivePage);
        auto *readings = receivePage->findChild<QScrollArea *>();
        QVERIFY(readings && last->isVisible());
        QTRY_VERIFY(readings->viewport()->rect().contains(last->mapTo(readings->viewport(), last->rect().bottomLeft())));
        QCOMPARE(readings->verticalScrollBar()->maximum(), 0);
    }

    void narrowMaintenanceAndAccessibleNames()
    {
        MainWindow window;
        window.resize(480,360);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        for (const auto *name : {"canDeviceIndex", "logText", "canDeviceType"}) {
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
        QCOMPARE(entry->accessibleDescription(), QStringLiteral("运行状态、版本信息、设备配置"));
        QVERIFY(hasLabelText(*entry, QStringLiteral("设备连接")));
        QVERIFY(hasLabelText(*entry, QStringLiteral("运行状态、版本信息、设备配置")));
        QVERIFY(!window.findChild<QFocusFrame *>());
        QTRY_COMPARE(nav->verticalScrollBar()->maximum(), 0);
        const QRect entryGeom=entry->geometry();
        entry->setFocus(Qt::TabFocusReason);
        QCoreApplication::processEvents();
        QCOMPARE(entry->geometry(), entryGeom);
        entry->click();
        QTRY_VERIFY(scroll->isVisible());
        QVERIFY(nav->findItems(QStringLiteral("设备配置"),Qt::MatchExactly).isEmpty());
        auto *section=scroll->findChild<QWidget *>("maintenanceConfigSection");
        QVERIFY(section && section->isVisible());
        for (auto name:{"configReadDevice","configWriteDevice","configRestoreDevice","configLoadDraft","configSaveDraft"}) {
            auto *action=section->findChild<QPushButton *>(name);
            QVERIFY(action && action->isVisible());
        }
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
        // Check clipping by the scroll viewport as well as by the window.
        QTRY_VERIFY(!error->size().isEmpty() && QRegion(error->rect()).subtracted(error->visibleRegion()).isEmpty());
    }

    void narrowSettingsFeedback()
    {
        MainWindow window;
        window.resize(365, 480);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QPushButton *>("settingsNav")->click();
        auto *ip = window.findChild<QLineEdit *>("maintenanceTargetIp");
        auto *unit = window.findChild<QComboBox *>("detectorUnitChoiceCo");
        auto *custom = window.findChild<QLineEdit *>("detectorUnitCustomCo");
        auto *save = window.findChild<QPushButton *>("saveSettings");
        auto *message = window.findChild<QLabel *>("settingsSaveMessage");
        QVERIFY(ip && unit && custom && save && message);
        QScrollArea *scroll = nullptr;
        for (QWidget *p = save->parentWidget(); p; p = p->parentWidget()) {
            if (auto *area = qobject_cast<QScrollArea *>(p)) { scroll = area; break; }
        }
        QVERIFY(scroll);
        const auto inView = [scroll](QWidget *widget) {
            auto *view = scroll->viewport();
            return widget->isVisible() && view->rect().contains(QRect(widget->mapTo(view, QPoint()), widget->size()));
        };
        const auto submit = [scroll, save] {
            QCoreApplication::processEvents();
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
            save->setFocus(Qt::TabFocusReason);
            QTest::keyClick(save, Qt::Key_Space);
        };
        const QString savedIpBefore = WidetempMaintenance::savedAddress().toString();
        const auto savedUnitsBefore = DetectorReadoutStyle::saved();
        const auto savedTheme = LocalPreferences::themeChoice();
        const auto savedTimeout = ConfigManager::savedNetworkSettings().canTimeoutSec;
        auto *theme = window.findChild<QComboBox *>("workbenchTheme");
        auto *timeout = window.findChild<QLineEdit *>("localCanTimeout");
        QVERIFY(theme && timeout);
        theme->setCurrentIndex(savedTheme == 0 ? 1 : 0);
        timeout->setText(QString::number(savedTimeout + 1));
        unit->setCurrentIndex(unit->count() - 1);
        custom->setText("ppb");
        submit();
        QCOMPARE(message->property("tone").toString(), "danger");
        QVERIFY(message->text().contains(QStringLiteral("CO")));
        QVERIFY(custom->property("invalid").toBool());
        QTRY_VERIFY(custom->hasFocus());
        QCOMPARE(DetectorReadoutStyle::saved()[DetectorReadoutStyle::Co].selection,
                 savedUnitsBefore[DetectorReadoutStyle::Co].selection);
        QCOMPARE(DetectorReadoutStyle::saved()[DetectorReadoutStyle::Co].custom,
                 savedUnitsBefore[DetectorReadoutStyle::Co].custom);
        QCOMPARE(LocalPreferences::themeChoice(), savedTheme);
        QCOMPARE(ConfigManager::savedNetworkSettings().canTimeoutSec, savedTimeout);
        QTRY_VERIFY_WITH_TIMEOUT(inView(message) && inView(custom), 1000);
        unit->setCurrentIndex(0);
        QVERIFY(!custom->property("invalid").toBool());
        submit();
        QCOMPARE(message->property("tone").toString(), "ok");
        QTRY_VERIFY_WITH_TIMEOUT(inView(message), 1000);
        ip->setText("192.0.2.400");
        submit();
        QVERIFY(ip->property("invalid").toBool());
        QTRY_VERIFY(ip->hasFocus());
        QCOMPARE(WidetempMaintenance::savedAddress().toString(), savedIpBefore);
        QTRY_VERIFY_WITH_TIMEOUT(inView(message) && inView(ip), 1000);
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
        auto *save=window.findChild<QPushButton *>("saveSettings");
        auto *result=window.findChild<QLabel *>("settingsSaveMessage");
        QVERIFY(settings && ip && save && result);
        QTest::mouseClick(settings,Qt::LeftButton);
        const auto enter=[ip](const QString &value) {
            QTest::mouseClick(ip,Qt::LeftButton);
            ip->selectAll();
            QTest::keyClicks(ip,value);
        };
        const auto stored=[] { return WidetempMaintenance::savedAddress().toString(); };
        const auto editing=[=] {
            return result->isVisible() && result->text().contains(QStringLiteral("有未保存的更改"))
                && ip->accessibleDescription().isEmpty()
                && !ip->property("invalid").toBool() && !result->property("tone").isValid();
        };
        enter("192.0.2.11");
        QTest::mouseClick(save,Qt::LeftButton);
        QCOMPARE(stored(),QString("192.0.2.11"));
        QVERIFY(result->isVisible() && result->text().contains("已保存"));
        enter("999.999.999.999");
        QVERIFY(editing());
        QCOMPARE(stored(),QString("192.0.2.11"));
        QTest::mouseClick(save,Qt::LeftButton);
        QVERIFY(result->isVisible() && ip->property("invalid").toBool());
        QVERIFY(ip->accessibleDescription().contains("IPv4"));
        QTRY_VERIFY(ip->hasFocus());
        QCOMPARE(stored(),QString("192.0.2.11"));
        enter("192.0.2.22");
        QVERIFY(editing());
        QCOMPARE(stored(),QString("192.0.2.11"));
        save->setFocus(Qt::TabFocusReason);
        QTest::keyClick(save,Qt::Key_Space);
        QCOMPARE(stored(),QString("192.0.2.22"));
        QCOMPARE(result->property("tone").toString(),QString("ok"));
        QVERIFY(result->text().contains("重连") && result->text().contains("读取新设备")
                && result->text().contains("仍用旧目标"));
        ip->clear();
        QVERIFY(editing());
        enter("192.0.2.22");
        QVERIFY(result->isHidden() && result->text().isEmpty());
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
        QTest::mouseClick(nav->viewport(),Qt::LeftButton,{},nav->visualItemRect(nav->item(1)).center());
        QTRY_COMPARE(nav->currentRow(),1);
        window.findChild<QPushButton *>("canReceiveEntry")->click();
        FluentUI::applyTheme(dark);
        QCoreApplication::processEvents();
        auto *bar=view->horizontalScrollBar();
        auto *outer=qobject_cast<QScrollArea *>(rx->parentWidget()->parentWidget());
        QVERIFY(outer);

        CanMonitorSnapshot sample{};
        sample.receivedMask=0xff;
        sample.expiredMask=0;
        sample.commonConfirmed=true;
        sample.source=QStringLiteral("设备 0 · CAN0");
        sample.packet.sysAlarmState2=2;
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
        const QList<int> widths={window.minimumWidth(),360,480,620,800,1024,1200};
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
                if (live) {
                    QCOMPARE(rx->findChild<QLabel *>("lblSysAlarmState2")->text(), QStringLiteral("2级火警"));
                    for (const auto *id : {"lblCanSource", "lblSysAlarmState2"}) {
                        const auto *value = rx->findChild<QLabel *>(id);
                        QVERIFY(value && !value->wordWrap());
                        QTRY_VERIFY2(value->width() >= value->sizeHint().width(), id);
                    }
                    QCOMPARE(outer->horizontalScrollBar()->maximum(), 0);
                }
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
        rx->setDetectorCount(2);
        rx->initCanStatusUi();
        QCoreApplication::processEvents();
        QTRY_COMPARE(first->mapTo(rx,QPoint()).y(), rx->findChild<QLabel *>("lblTemp_1")->mapTo(rx,QPoint()).y());
        rx->setDetectorCount(0);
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
        window.resize(640, 480);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *settingsNav=window.findChild<QPushButton *>("settingsNav");
        auto *theme=window.findChild<QComboBox *>("workbenchTheme");
        QVERIFY(settingsNav && theme);
        settingsNav->click();
        QTRY_VERIFY(theme->isVisible());
        QScrollArea *scroll=nullptr;
        for (QWidget *w=theme->parentWidget(); w; w=w->parentWidget()) {
            if (auto *area=qobject_cast<QScrollArea *>(w)) { scroll=area; break; }
        }
        QVERIFY(scroll);
        QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
        scroll->verticalScrollBar()->setValue(0);
        QCoreApplication::processEvents();
        const auto beforeTheme=theme->currentIndex();
        const int beforeScroll=scroll->verticalScrollBar()->value();
        QTest::mouseMove(theme,QPoint(theme->width()/2,theme->height()/2));
        QWheelEvent wheel(theme->rect().center(),theme->mapToGlobal(theme->rect().center()),
                         QPoint(0,-120),QPoint(0,-120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(theme,&wheel);
        QCOMPARE(theme->currentIndex(),beforeTheme);
        QVERIFY2(scroll->verticalScrollBar()->value()>beforeScroll,
                 "wheel over closed combo did not scroll enclosing QScrollArea");

        theme->setCurrentIndex(0);
        theme->setFocus(Qt::TabFocusReason);
        QTest::keyClick(theme,Qt::Key_Down);
        QCOMPARE(theme->currentIndex(),1);
        QTest::keyClick(theme,Qt::Key_Up);
        QCOMPARE(theme->currentIndex(),0);
    }

    void settingsTabFollowsVisibleOrder()
    {
        LocalNetworkSettings initial;
        initial.canTimeoutSec=19;
        QVERIFY(ConfigManager::saveNetworkSettings(initial).isEmpty());
        ConfigManager::instance()->loadSettings();
        MainWindow window;
        window.resize(920,650);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QPushButton *>("settingsNav")->click();
        auto *timeoutEdit=window.findChild<QLineEdit *>("localCanTimeout");
        auto *timeoutDecrease=window.findChild<QPushButton *>("localCanTimeoutDecrease");
        auto *saveSettings=window.findChild<QPushButton *>("saveSettings");
        QVERIFY(timeoutEdit && timeoutDecrease && saveSettings);
        timeoutDecrease->setFocus(Qt::TabFocusReason);
        QStringList actual;
        QWidget *cursor=timeoutDecrease;
        for (int i=0;i<3 && cursor;++i) {
            actual.append(cursor->objectName().isEmpty() ? QString::fromLatin1(cursor->metaObject()->className()) : cursor->objectName());
            QTest::keyClick(cursor,Qt::Key_Tab);
            cursor=window.focusWidget();
        }
        qInfo() << "Tab chain" << actual;
        const QStringList expected{
            QStringLiteral("localCanTimeoutDecrease"),
            QStringLiteral("localCanTimeout"),
            QStringLiteral("localCanTimeoutIncrease")
        };
        QCOMPARE(actual, expected);
        saveSettings->setFocus(Qt::TabFocusReason);
        QTest::keyClick(saveSettings,Qt::Key_Tab);
        QCOMPARE(window.focusWidget()->objectName(), QStringLiteral("resetSettingsDefaults"));
        QCOMPARE(ConfigManager::savedNetworkSettings().canTimeoutSec,19);
    }

    void canNavigation()
    {
        MainWindow window;
        auto *pages=window.findChild<QTabWidget *>("workbenchPages");
        auto *stack=window.findChild<QStackedWidget *>("canStack");
        QVERIFY(pages && stack);
        QCOMPARE(pages->count(),3);
        QCOMPARE(pages->tabText(1),QStringLiteral("CAN 通信"));
        pages->setCurrentIndex(1);
        window.resize(480,360);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        for (const auto &id:QStringList{"canGateway","canReceive","canSend","canEncode"}) {
            auto *entry=stack->findChild<QPushButton *>(id+"Entry");
            auto *back=stack->findChild<QPushButton *>(id+"Back");
            QVERIFY(entry && back && entry->isVisible());
            entry->click();
            QVERIFY(back->isVisible());
            if (id == "canEncode") {
                auto *number = stack->findChild<QComboBox *>("detectorNumber");
                auto *encode = stack->findChild<QPushButton *>("encodeDetector");
                QVERIFY(number && encode && !encode->isEnabled());
                QCOMPARE(number->count(), 8);
                for (int n : {0, 1, 8, 9, 100, 254, 255}) {
                    number->setEditText(QString::number(n));
                    QCOMPARE(number->lineEdit()->hasAcceptableInput(), n >= 1 && n <= 254);
                }
            }
            QCOMPARE(back->text(),QStringLiteral("返回 CAN 通信"));
            QVERIFY(!back->icon().isNull());
            back->click();
            QCOMPARE(stack->currentIndex(),0);
        }
        for (auto id:{"localCanRxIp","localCanTxIp","localCanRxPort","localCanTxPort","localCanTxInterface","comboCanTxInterface"})
            QVERIFY(!window.findChild<QWidget *>(id));
        QVERIFY(stack->findChild<QWidget *>("canChannelList")->isHidden());
        QVERIFY(!stack->findChild<QPushButton *>("btnStartSend")->isEnabled());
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
        QTest::mouseClick(nav->viewport(),Qt::LeftButton,{},nav->visualItemRect(nav->item(1)).center());
        QTRY_COMPARE(pages->currentIndex(),1);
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
        auto *rail=window.findChild<QWidget *>("rail");
        QVERIFY(shade && rail);
        if (!FluentMotion::reducedMotion(rail))
            QCOMPARE(rail->x(), -rail->width());
        QTRY_VERIFY(shade->isVisible());
        nav->setFocus(Qt::TabFocusReason);
        QTest::keyClick(nav,Qt::Key_Down);
        QCoreApplication::processEvents();
        QCOMPARE(pages->currentIndex(),pages->count()-1);
        QTest::keyClick(nav,Qt::Key_Return);
        QTRY_COMPARE(pages->currentIndex(),nav->currentRow());
        QVERIFY(!shade->isVisible());
        QCOMPARE(rail->x(), 0);
        QTest::qWait(FluentMotion::ModerateMs + 30);
        QCOMPARE(rail->x(), 0);
        window.resize(1200,780);
    }

    void unifiedSaveAppliesRuntimeSettingsAndPreservesLegacyNetwork()
    {
        QVariantMap network{{"canRxPort", 4001}, {"canTxPort", 4002}, {"canTimeoutSec", 3},
                            {"canRxAddress", "192.0.2.1"}, {"canTxAddress", "192.0.2.2"},
                            {"canTxBindAddress", "192.0.2.3"}};
        QVERIFY(LocalPreferences::saveValues({{"network/local", network}}));
        ConfigManager::instance()->loadSettings();
        QVERIFY(LocalPreferences::saveValues({{"modbus/detectorDisplayCount", 2}}));
        MainWindow window;
        auto *timeout = window.findChild<QLineEdit *>("localCanTimeout");
        auto *count = window.findChild<QSpinBox *>("modbusDetectorDisplayCount");
        auto *save = window.findChild<QPushButton *>("saveSettings");
        auto *modbus = window.findChild<ModbusUptimeWidget *>();
        auto *card = window.findChild<QWidget *>("detectorCard3");
        auto *receiver = window.findChild<CanReceiver *>();
        QVERIFY(timeout && !count && save && modbus && card && receiver);
        timeout->setText("7");
        QVERIFY(!card->isHidden());
        QCOMPARE(receiver->canTimeoutSec(), 3);
        save->click();
        QVERIFY(!card->isHidden());
        QCOMPARE(receiver->canTimeoutSec(), 7);
        QCOMPARE(ConfigManager::instance()->canTimeoutSec(), 7);
        network["canTimeoutSec"] = 7;
        QCOMPARE(LocalPreferences::readValue("network/local").toMap(), network);
        QVERIFY(ConfigManager::saveNetworkSettings({9}).isEmpty());
        network["canTimeoutSec"] = 9;
        QCOMPARE(LocalPreferences::readValue("network/local").toMap(), network);
    }

#ifdef Q_OS_WIN
    void lockedSettingsKeepOriginalValuesAndAllowRetry()
    {
        const QString original = QStringLiteral("192.0.2.1");
        const QString next = QStringLiteral("192.0.2.2");
        QVERIFY(WidetempMaintenance::saveAddress(original).isEmpty());
        QVERIFY(ConfigManager::saveNetworkSettings({3}).isEmpty());
        ConfigManager::instance()->loadSettings();
        QVERIFY(LocalPreferences::saveThemeChoice(0));
        QVERIFY(DetectorReadoutStyle::save({}).isEmpty());
        QVERIFY(LocalPreferences::saveValues({{"modbus/detectorDisplayCount", 2}}));
        MainWindow window;
        auto *ip = window.findChild<QLineEdit *>("maintenanceTargetIp");
        auto *timeout = window.findChild<QLineEdit *>("localCanTimeout");
        auto *count = window.findChild<QSpinBox *>("modbusDetectorDisplayCount");
        auto *save = window.findChild<QPushButton *>("saveSettings");
        auto *result = window.findChild<QLabel *>("settingsSaveMessage");
        QVERIFY(ip && timeout && !count && save && result);
        auto *theme = window.findChild<QComboBox *>("workbenchTheme");
        auto *unit = window.findChild<QComboBox *>("detectorUnitChoiceTemperature");
        auto *live = window.findChild<QLabel *>("detector1TemperatureUnit");
        auto *receiver = window.findChild<CanReceiver *>();
        auto *modbus = window.findChild<ModbusUptimeWidget *>();
        QVERIFY(theme && unit && live && receiver && modbus);
        theme->setCurrentIndex(1);
        unit->setCurrentIndex(1);
        const auto preview = qApp->palette().window().color();
        ip->setText(next);
        timeout->setText(QStringLiteral("9"));

        QFile file(LocalPreferences::open().fileName());
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto before = file.readAll();
        file.close();
        {
            // Deny replacement of the isolated INI while still allowing reads.
            const HANDLE lock = CreateFileW(file.fileName().toStdWString().c_str(), GENERIC_READ,
                                            FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            QVERIFY(lock != INVALID_HANDLE_VALUE);
            const auto release = qScopeGuard([lock] { CloseHandle(lock); });
            save->click();
            QVERIFY(result->text().contains(QStringLiteral("无法保存设置")));
            QVERIFY(result->text().contains(QStringLiteral("预览")));
            QCOMPARE(theme->currentIndex(), 1);
            QCOMPARE(qApp->palette().window().color(), preview);
            QCOMPARE(LocalPreferences::themeChoice(), 0);
            QCOMPARE(DetectorReadoutStyle::saved()[0].selection, 0);
            QVERIFY(live->accessibleName().contains(QStringLiteral("℃")));
            QCOMPARE(receiver->canTimeoutSec(), 3);
            QCOMPARE(ConfigManager::instance()->canTimeoutSec(), 3);
            QCOMPARE(WidetempMaintenance::savedAddress().toString(), original);
            QCOMPARE(ConfigManager::savedNetworkSettings().canTimeoutSec, 3);
        }
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), before);
        file.close();
        save->click();
        QCOMPARE(WidetempMaintenance::savedAddress().toString(), next);
        QCOMPARE(ConfigManager::savedNetworkSettings().canTimeoutSec, 9);
        QCOMPARE(LocalPreferences::themeChoice(), 1);
        QCOMPARE(DetectorReadoutStyle::saved()[0].selection, 1);
        QVERIFY(live->accessibleName().contains(QStringLiteral("摄氏度")));
        QCOMPARE(receiver->canTimeoutSec(), 9);
    }
#endif

    void settingsCombosPersistLocalChoices()
    {
        QVERIFY(LocalPreferences::saveThemeChoice(0));
        LocalNetworkSettings initial;
        initial.canTimeoutSec = 19;
        QVERIFY(ConfigManager::saveNetworkSettings(initial).isEmpty());
        ConfigManager::instance()->loadSettings();

        MainWindow window;
        window.resize(1180, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        auto *settingsNav = window.findChild<QPushButton *>(QStringLiteral("settingsNav"));
        auto *saveSettings = window.findChild<QPushButton *>(QStringLiteral("saveSettings"));
        auto *resetDefaults = window.findChild<QPushButton *>(QStringLiteral("resetSettingsDefaults"));
        auto *theme = window.findChild<QComboBox *>(QStringLiteral("workbenchTheme"));
        auto *timeoutEdit = window.findChild<QLineEdit *>(QStringLiteral("localCanTimeout"));
        auto *result = window.findChild<QLabel *>(QStringLiteral("settingsSaveMessage"));
        QVERIFY(settingsNav && saveSettings && resetDefaults && theme && timeoutEdit && result);
        settingsNav->click();
        QTRY_VERIFY(theme->isVisible());
        QVERIFY(saveSettings->isVisible());
        QVERIFY(resetDefaults->isVisible());
        QVERIFY(resetDefaults->isEnabled());
        QVERIFY(hasLabelText(window, QStringLiteral("设置")));
        QVERIFY(hasLabelText(window, QStringLiteral("常规与通信")));
        QVERIFY(hasLabelText(window, QStringLiteral("探测器显示")));
        QVERIFY(hasLabelText(window, QStringLiteral("关于")));
        QVERIFY(hasLabelText(window, QStringLiteral("0.1.0")));
        QVERIFY(!hasLabelText(window, QStringLiteral("重启上位机后生效")));
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("saveMaintenanceTargetIp")));
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("saveDetectorUnits")));
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("saveLocalNetworkSettings")));
        for (auto *label : window.findChildren<QLabel *>()) {
            if (label->buddy() == theme)
                QVERIFY2(qAbs(label->mapTo(&window, label->rect().center()).y()
                              - theme->mapTo(&window, theme->rect().center()).y()) <= 1,
                         qPrintable(QStringLiteral("theme row misaligned: labelY=%1 comboY=%2")
                             .arg(label->mapTo(&window, label->rect().center()).y())
                             .arg(theme->mapTo(&window, theme->rect().center()).y())));
        }

        // Theme combo previews without persisting until Save is clicked.
        QCOMPARE(theme->count(), 3);
        QCOMPARE(theme->itemText(0), QStringLiteral("浅色"));
        QCOMPARE(theme->itemText(1), QStringLiteral("深色"));
        QCOMPARE(theme->itemText(2), QStringLiteral("跟随系统"));
        QCOMPARE(theme->currentIndex(), 0);
        theme->setCurrentIndex(1);
        QCOMPARE(LocalPreferences::themeChoice(), 0);
        QVERIFY(result->isVisible() && result->text().contains(QStringLiteral("预览")));
        timeoutEdit->setText(QStringLiteral("7"));
        saveSettings->click();
        QTRY_COMPARE(LocalPreferences::themeChoice(), 1);
        QCOMPARE(ConfigManager::savedNetworkSettings().canTimeoutSec, 7);
        QVERIFY(result->isVisible() && result->text().contains(QStringLiteral("已保存，所有设置已生效")));

        // Detector unit combos toggle custom labels and save through the unified Save button.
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
        QVERIFY(tempCombo && tempCustom);
        QVERIFY(!tempCustom->isVisible());
        tempCombo->setCurrentIndex(tempCombo->count() - 1);
        QVERIFY(tempCustom->isVisible());
        tempCustom->setText(QStringLiteral("测试单位"));
        saveSettings->click();
        QTRY_VERIFY(result->text().contains(QStringLiteral("已保存，所有设置已生效")));
        const auto savedUnits = Readout::saved();
        QCOMPARE(savedUnits[Readout::Temperature].selection, int(Readout::presets(Readout::Temperature).size()));
        QCOMPARE(savedUnits[Readout::Temperature].custom, QStringLiteral("测试单位"));

        // Restore Defaults resets all draft controls and disables itself until edited again.
        resetDefaults->setFocus(Qt::TabFocusReason);
        QTest::keyClick(resetDefaults, Qt::Key_Space);
        QTRY_COMPARE(window.focusWidget(), saveSettings);
        QCOMPARE(theme->currentIndex(), 2);
        QCOMPARE(timeoutEdit->text(), QStringLiteral("3"));
        QCOMPARE(tempCombo->currentIndex(), 0);
        QVERIFY(!tempCustom->isVisible());
        QVERIFY(!resetDefaults->isEnabled());
        QVERIFY(result->isVisible() && result->text().contains(QStringLiteral("已恢复为默认设置")));
        saveSettings->click();
        QTRY_COMPARE(LocalPreferences::themeChoice(), 2);
        QCOMPARE(ConfigManager::savedNetworkSettings().canTimeoutSec, 3);
        QCOMPARE(Readout::saved()[Readout::Temperature].selection, 0);
        tempCombo->setCurrentIndex(tempCombo->count() - 1);
        tempCustom->setText(QStringLiteral("备用"));
        tempCombo->setCurrentIndex(0);
        QVERIFY(!resetDefaults->isEnabled());
        QVERIFY(result->isHidden());
        theme->setCurrentIndex(1);
        saveSettings->click();
        theme->setCurrentIndex(2);
        QVERIFY(!resetDefaults->isEnabled());
        QVERIFY(result->isVisible() && result->text().contains(QStringLiteral("有未保存的更改")));
        QVERIFY(result->text().contains(QStringLiteral("预览")));
        QCOMPARE(LocalPreferences::themeChoice(), 1);
    }
};

QTEST_MAIN(MainWindowSettingsTest)
#include "mainwindow_settings_test.moc"
