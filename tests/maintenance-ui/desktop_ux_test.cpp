// SPDX-License-Identifier: GPL-3.0-or-later
#include "cansender.h"
#include "cansenderwidget.h"
#include "configmanager.h"
#include "etherconfigwidget.h"
#include "fluentui.h"
#include "networkmanager.h"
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

    void etherConfigDefaultsAndAckTimeout()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        etherconfigwidget widget;
        widget.setAckTimeoutMs(120);
        // No auto-start checkbox; gateway wording applied.
        QVERIFY(!widget.findChild<QCheckBox *>(QStringLiteral("checkAutoOnStart")));
        bool hasGatewayTitle = false;
        for (auto *lbl : widget.findChildren<QLabel *>())
            hasGatewayTitle |= lbl->text() == QStringLiteral("网关配置");
        QVERIFY(hasGatewayTitle);
        QCOMPARE(widget.findChild<QLabel *>(QStringLiteral("label"))->text(), QStringLiteral("网关 IP"));
        QCOMPARE(widget.findChild<QLabel *>(QStringLiteral("label_2"))->text(), QStringLiteral("网关端口"));
        QCOMPARE(widget.findChild<QLabel *>(QStringLiteral("label_3"))->text(), QStringLiteral("目标 BMS IP"));

        auto *log = widget.findChild<QTextEdit *>(QStringLiteral("textEditLog"));
        QVERIFY(log);
        QCOMPARE(log->font().weight(), QFont::Normal);
        QVERIFY(!log->font().bold());
        QCOMPARE(log->font().family(), QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
        QVERIFY(log->fontMetrics().height() > 0);

        auto *btnConnect = widget.findChild<QPushButton *>(QStringLiteral("btnConnect"));
        auto *btnSend = widget.findChild<QPushButton *>(QStringLiteral("btnSendAll"));
        QVERIFY(btnConnect && btnSend);
        QCOMPARE(btnConnect->text(), QStringLiteral("连接"));
        QVERIFY(!btnSend->isEnabled());

        widget.findChild<QLineEdit *>(QStringLiteral("lineEditIp"))->setText(QStringLiteral("127.0.0.1"));
        widget.findChild<QSpinBox *>(QStringLiteral("spinBoxPort"))->setValue(server.serverPort());
        btnConnect->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QVERIFY(peer);
        QTRY_COMPARE(btnConnect->text(), QStringLiteral("断开"));
        QVERIFY(btnSend->isEnabled());

        // Server accepts TCP but sends no echo -> sequence must time out and abort.
        btnSend->click();
        QVERIFY(!btnSend->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(peer->bytesAvailable() >= 13, 1000);
        QCOMPARE(QString::fromLatin1(peer->read(13).toHex()),
                 QStringLiteral("100000080102050100c0a83c0b"));
        QTRY_VERIFY_WITH_TIMEOUT(btnSend->isEnabled(), 2000);
        const QString logText = log->toPlainText();
        QVERIFY(logText.contains(QStringLiteral("超时")));
        QVERIFY(logText.contains(QStringLiteral("配置序列已中止")));
        QVERIFY(logText.contains(QStringLiteral("第 1 步回显超时")));
        QTest::qWait(350); // No delayed next step may fire after timeout.
        QVERIFY(peer->bytesAvailable() == 0);
        btnConnect->click();
        QTRY_COMPARE(btnConnect->text(), QStringLiteral("连接"));
    }

    void etherConfigIgnoresMismatchedEchoAndAllowsFreshSequence()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        etherconfigwidget widget;
        widget.setAckTimeoutMs(1200);
        auto *ip = widget.findChild<QLineEdit *>(QStringLiteral("lineEditIp"));
        auto *port = widget.findChild<QSpinBox *>(QStringLiteral("spinBoxPort"));
        auto *btnConnect = widget.findChild<QPushButton *>(QStringLiteral("btnConnect"));
        auto *btnSend = widget.findChild<QPushButton *>(QStringLiteral("btnSendAll"));
        auto *log = widget.findChild<QTextEdit *>(QStringLiteral("textEditLog"));
        QVERIFY(ip && port && btnConnect && btnSend && log);
        const auto readFrame = [](QTcpSocket *peer) {
            if (!QTest::qWaitFor([peer] { return peer->bytesAvailable() >= 13; }, 2000))
                return QByteArray();
            return peer->read(13);
        };

        ip->setText(QStringLiteral("not-an-ip"));
        btnConnect->click();
        QVERIFY(log->toPlainText().contains(QStringLiteral("网关 IP 无效")));
        QCOMPARE(btnConnect->text(), QStringLiteral("连接"));
        QVERIFY(!btnSend->isEnabled());

        ip->setText(QStringLiteral("127.0.0.1"));
        port->setValue(server.serverPort());
        btnConnect->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QVERIFY(peer);
        QTRY_COMPARE(btnConnect->text(), QStringLiteral("断开"));
        QVERIFY(btnSend->isEnabled());

        btnSend->click();
        const QByteArray first = readFrame(peer);
        QCOMPARE(QString::fromLatin1(first.toHex()), QStringLiteral("100000080102050100c0a83c0b"));
        QByteArray wrong = first;
        wrong[wrong.size() - 1] = static_cast<char>(wrong.at(wrong.size() - 1) ^ 0x01);
        peer->write(wrong);
        QVERIFY(peer->flush());
        QTRY_VERIFY(log->toPlainText().contains(QStringLiteral("回显与上次发送不一致")));
        QTest::qWait(280);
        QVERIFY2(peer->bytesAvailable() == 0, "mismatched echo must not advance the sequence");
        QVERIFY(!btnSend->isEnabled());
        peer->write(first);
        QVERIFY(peer->flush());
        const QByteArray second = readFrame(peer);
        QCOMPARE(QString::fromLatin1(second.toHex()), QStringLiteral("10000008010301000000000000"));
        QVERIFY(log->toPlainText().contains(QStringLiteral("回显与上次发送一致")));

        // Losing the connection mid-sequence aborts cleanly and permits reconnect.
        peer->disconnectFromHost();
        QTRY_VERIFY_WITH_TIMEOUT(btnConnect->text() == QStringLiteral("连接"), 2000);
        QVERIFY(!btnSend->isEnabled());
        QVERIFY(log->toPlainText().contains(QStringLiteral("TCP 已断开"))
                || log->toPlainText().contains(QStringLiteral("套接字错误")));
        QTest::qWait(280);
        btnConnect->click();
        QTRY_VERIFY(server.hasPendingConnections());
        peer = server.nextPendingConnection();
        QVERIFY(peer);
        QTRY_COMPARE(btnConnect->text(), QStringLiteral("断开"));
        QVERIFY(btnSend->isEnabled());
        btnSend->click();
        const QByteArray fresh = readFrame(peer);
        QCOMPARE(QString::fromLatin1(fresh.toHex()), QStringLiteral("100000080102050100c0a83c0b"));
    }

    void etherConfigIgnoresDuplicateEcho()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        etherconfigwidget widget;
        widget.setAckTimeoutMs(1000);
        widget.findChild<QLineEdit *>(QStringLiteral("lineEditIp"))->setText(QStringLiteral("127.0.0.1"));
        widget.findChild<QSpinBox *>(QStringLiteral("spinBoxPort"))->setValue(server.serverPort());
        auto *btnConnect = widget.findChild<QPushButton *>(QStringLiteral("btnConnect"));
        auto *btnSend = widget.findChild<QPushButton *>(QStringLiteral("btnSendAll"));
        btnConnect->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QVERIFY(peer);
        QTRY_COMPARE(btnConnect->text(), QStringLiteral("断开"));
        QVERIFY(btnSend->isEnabled());

        btnSend->click();
        const auto readFrame = [peer] {
            if (!QTest::qWaitFor([peer] { return peer->bytesAvailable() >= 13; }, 2000))
                return QByteArray();
            return peer->read(13);
        };
        const QByteArray first = readFrame();
        QCOMPARE(QString::fromLatin1(first.toHex()), QStringLiteral("100000080102050100c0a83c0b"));

        // Duplicate echo within the 200 ms inter-step delay must not skip saving to EEPROM.
        peer->write(first + first);
        QVERIFY(peer->flush());
        const QByteArray second = readFrame();
        QCOMPARE(QString::fromLatin1(second.toHex()), QStringLiteral("10000008010301000000000000"));
        btnConnect->click();
    }

    void etherConfigPositiveAckSequence()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        etherconfigwidget widget;
        widget.setAckTimeoutMs(1500);
        widget.findChild<QLineEdit *>(QStringLiteral("lineEditIp"))->setText(QStringLiteral("127.0.0.1"));
        widget.findChild<QSpinBox *>(QStringLiteral("spinBoxPort"))->setValue(server.serverPort());
        auto *btnConnect = widget.findChild<QPushButton *>(QStringLiteral("btnConnect"));
        auto *btnSend = widget.findChild<QPushButton *>(QStringLiteral("btnSendAll"));
        auto *log = widget.findChild<QTextEdit *>(QStringLiteral("textEditLog"));
        QVERIFY(log);
        btnConnect->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QVERIFY(peer);
        QTRY_COMPARE(btnConnect->text(), QStringLiteral("断开"));
        QVERIFY(btnSend->isEnabled());

        btnSend->click();
        const auto readFrame = [peer] {
            if (!QTest::qWaitFor([peer] { return peer->bytesAvailable() >= 13; }, 2500))
                return QByteArray();
            return peer->read(13);
        };
        const QByteArray step0 = readFrame();
        QCOMPARE(QString::fromLatin1(step0.toHex()), QStringLiteral("100000080102050100c0a83c0b"));
        peer->write(step0);
        QVERIFY(peer->flush());

        const QByteArray step1 = readFrame();
        QCOMPARE(QString::fromLatin1(step1.toHex()), QStringLiteral("10000008010301000000000000"));
        peer->write(step1);
        QVERIFY(peer->flush());

        const QByteArray step2 = readFrame();
        QCOMPARE(QString::fromLatin1(step2.toHex()), QStringLiteral("10000008010302000000000000")); // reboot command
        QVERIFY(!btnSend->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(btnSend->isEnabled(), 5000);
        QVERIFY(log->toPlainText().contains(QStringLiteral("发送序列完成。")));
        QVERIFY(log->toPlainText().contains(QStringLiteral("应答 ACK：回显与上次发送一致")));
        btnConnect->click();
        QTRY_COMPARE(btnConnect->text(), QStringLiteral("连接"));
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

    void canSenderSafetyBindFailureAndLoopbackSend()
    {
        QTemporaryDir settingsDir;
        QVERIFY(settingsDir.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
        QVERIFY(ConfigManager::saveNetworkSettings(LocalNetworkSettings{}).isEmpty());
        ConfigManager::instance()->loadSettings();

        NetworkManager nm;
        CanSender sender(&nm);
        QUdpSocket rx;
        QVERIFY(rx.bind(QHostAddress::LocalHost, 0));
        sender.setTarget(QHostAddress::LocalHost, rx.localPort());

        // Explicit bind to an unassignable TEST-NET-1 IP must fail without silent AnyIPv4 fallback.
        sender.setBindAddress(QHostAddress(QStringLiteral("192.0.2.254")));
        QVERIFY(!sender.sendTemperature(25, 1));
        QVERIFY(!sender.lastError().isEmpty());

        // Empty bind address uses system route and delivers to loopback.
        sender.setBindAddress(QHostAddress());
        QVERIFY(sender.sendTemperature(25, 1));
        QTRY_VERIFY(rx.hasPendingDatagrams());
        QByteArray dgram(rx.pendingDatagramSize(), '\0');
        QVERIFY(rx.readDatagram(dgram.data(), dgram.size()) == dgram.size());
        QCOMPARE(dgram.size(), qsizetype(13));
        QCOMPARE(static_cast<quint8>(dgram.at(0)), quint8(0xA8));
        QCOMPARE(dgram.mid(1, 4), QByteArray::fromHex("10FE0000"));
        QCOMPARE(static_cast<quint8>(dgram.at(5)), quint8(0x00));
        QCOMPARE(static_cast<quint8>(dgram.at(6)), quint8(0x02));
        QCOMPARE(static_cast<quint8>(dgram.at(7)), quint8(0x00));
        QCOMPARE(static_cast<quint8>(dgram.at(8)), quint8(25 + 40));
        QCOMPARE(static_cast<quint8>(dgram.at(9)), quint8(0x00));
        QVERIFY(static_cast<quint8>(dgram.at(10)) != 0);
        QCOMPARE(static_cast<quint8>(dgram.at(11)), quint8(0x01));
        quint8 checksum = 0;
        for (int i = 5; i <= 11; ++i)
            checksum = static_cast<quint8>(checksum + static_cast<quint8>(dgram.at(i)));
        QCOMPARE(static_cast<quint8>(dgram.at(12)), checksum);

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
        clickModal(QMessageBox::Yes);
        chkHigh->click();
        QVERIFY(chkHigh->isChecked());
        QCOMPARE(spinTemp->maximum(), 200);
        spinTemp->setValue(120);
        chkHigh->click();
        QVERIFY(!chkHigh->isChecked());
        QCOMPARE(spinTemp->maximum(), 79);
        QCOMPARE(spinTemp->value(), 79);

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
        sender.setBindAddress(QHostAddress(QStringLiteral("192.0.2.254")));
        QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(QStringLiteral("发送失败")), 1800);
        QCOMPARE(status1->text(), QStringLiteral("本帧未发送"));
        sender.setBindAddress(QHostAddress());
        QTRY_VERIFY_WITH_TIMEOUT(status1->text().contains(QStringLiteral("发送时间")), 1800);
        QCOMPARE(status->text(), QStringLiteral("● 正在发送"));

        // Turning simulation off while running cancels the timer and frees controls.
        chkSim->click();
        QVERIFY(!chkSim->isChecked());
        QVERIFY(!btnStart->isEnabled());
        QVERIFY(!btnStop->isEnabled());
        QCOMPARE(status->text(), QStringLiteral("■ 已停止发送"));

        // Refreshing NICs keeps an unavailable saved selection visible and bound.
        auto *comboIface = widget.findChild<QComboBox *>(QStringLiteral("comboCanTxInterface"));
        auto *refreshIface = widget.findChild<QPushButton *>(QStringLiteral("btnRefreshCanTxInterfaces"));
        QVERIFY(comboIface && refreshIface);
        QVERIFY(comboIface->count() >= 1);
        QVERIFY(comboIface->itemText(0).contains(QStringLiteral("自动")));
        comboIface->addItem(QStringLiteral("离线测试网卡"), QStringLiteral("192.0.2.254"));
        comboIface->setCurrentIndex(comboIface->count() - 1);
        refreshIface->click();
        QVERIFY(comboIface->findData(QStringLiteral("192.0.2.254")) >= 0);
        QVERIFY(comboIface->currentText().contains(QStringLiteral("当前未检测到")));
        QCOMPARE(sender.bindAddress(), QHostAddress(QStringLiteral("192.0.2.254")));
        comboIface->setCurrentIndex(0);
        QCOMPARE(sender.bindAddress(), QHostAddress());
        btnStop->click(); // already stopped
        QCOMPARE(status->text(), QStringLiteral("■ 已停止发送"));
    }
};

QTEST_MAIN(DesktopUxTest)
#include "desktop_ux_test.moc"
