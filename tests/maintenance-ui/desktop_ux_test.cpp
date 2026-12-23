// SPDX-License-Identifier: GPL-3.0-or-later
#include "cansender.h"
#include "cansenderwidget.h"
#include "configmanager.h"
#include "etherconfigwidget.h"
#include "fluentui.h"
#include "networkmanager.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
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
        QTRY_VERIFY_WITH_TIMEOUT(btnSend->isEnabled(), 2000);
        const QString logText = log->toPlainText();
        QVERIFY(logText.contains(QStringLiteral("超时")));
        QVERIFY(logText.contains(QStringLiteral("配置序列已中止")));
        btnConnect->click();
        QTRY_COMPARE(btnConnect->text(), QStringLiteral("连接"));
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
        QVERIFY(!dgram.isEmpty());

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
        btnStop->click();
        QVERIFY(btnStart->isEnabled());
        QVERIFY(!btnStop->isEnabled());
        QCOMPARE(status->text(), QStringLiteral("■ 已停止发送"));
    }
};

QTEST_MAIN(DesktopUxTest)
#include "desktop_ux_test.moc"
