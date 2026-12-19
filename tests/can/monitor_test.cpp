#include "canreceiverwidget.h"
#include "configmanager.h"

#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

class CanMonitorTest : public QObject
{
    Q_OBJECT

    QTemporaryDir settingsDir;

private slots:
    void initTestCase()
    {
        QVERIFY(settingsDir.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
        LocalNetworkSettings settings;
        settings.canTimeoutSec = 1;
        QVERIFY(ConfigManager::saveNetworkSettings(settings).isEmpty());
        ConfigManager::instance()->loadSettings();
    }

    void canRotationAtMinimumTimeout();
    void sourceAndCommonStatus();
    void listenerRetryAndRecovery();
};

void CanMonitorTest::canRotationAtMinimumTimeout()
{
    // Drive the actual production clock boundary without wall-clock sleeps.
    struct Receiver : CanReceiver {
        qint64 now = 0;
        qint64 elapsedMs() const override { return now; }
    } rx;
    quint8 received = 0, expired = 0;
    bool confirmed = false;
    int offline = 0;
    connect(&rx, &CanReceiver::signalCanOffline, this, [&]{ ++offline; });
    connect(&rx, &CanReceiver::signalUpdateCanUi, this,
            [&](const CanProbePacket &, const QString &, quint8 mask, quint8 stale, bool common) {
        received = mask;
        expired = stale;
        confirmed = common;
    });
    auto send = [&](int step) {
        rx.now = step * 200;
        CanProbePacket pkt{};
        pkt.probeIndex = quint8(1 + step % 8);
        rx.updateFromPacket(pkt, QStringLiteral("192.0.2.1"));
    };
    for (int i = 0; i < 24; ++i) {
        send(i);
        QCOMPARE(received, quint8(i < 7 ? (1u << (i+1)) - 1 : 0xff));
        QCOMPARE(expired, quint8(0));
        QCOMPARE(confirmed, i >= 7);
    }
    // Keep the link alive, but omit probe 2 for a full rotation + slack.
    send(24);
    send(26);
    // Probe 2 was last seen at 3400 ms. It expires even without new data.
    rx.now = 5399;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QVERIFY(confirmed);
    rx.now = 5400;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QCOMPARE(received, quint8(0xfd));
    QCOMPARE(expired, quint8(2));
    for (int i = 27; i <= 32; ++i)
        send(i);
    QCOMPARE(received, quint8(0xfd));
    QCOMPARE(expired, quint8(2));
    QVERIFY(!confirmed);
    QCOMPARE(offline, 0);
    send(33);
    QVERIFY(confirmed);
    rx.now += 999;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QCOMPARE(offline, 0);
    rx.now += 1;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QCOMPARE(offline, 1);
    send(39);
    QCOMPARE(received, quint8(0x80));
    QCOMPARE(expired, quint8(0));
    QVERIFY(!confirmed);
    // A new frame can beat the timer after the event loop was busy.
    send(44);
    QCOMPARE(offline, 2);
    QCOMPARE(received, quint8(0x10));
}

static QByteArray frame(int probe)
{
    QByteArray data = QByteArray::fromHex("a818ff301d01000028000a0700");
    data[5] = char(probe);
    return data;
}

static QString labelText(const QWidget &page, const QString &name)
{
    const auto *label = page.findChild<QLabel *>(name);
    return label ? label->text() : QString();
}

void CanMonitorTest::sourceAndCommonStatus()
{
    MainController controller;
    canreceiverwidget page(controller);
    auto *rx = controller.m_canReceiver;
    const QString a = QStringLiteral("192.0.2.1");
    const QString b = QStringLiteral("192.0.2.2");
    auto alarm = frame(1);
    alarm[6] = 0x40;
    alarm[7] = char(0x80);
    alarm[8] = 69;
    alarm[9] = 5;
    rx->handleCanUdp(alarm, a);
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("29"));
    QCOMPARE(labelText(page, "lblCO_1"), QStringLiteral("50"));
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("火警（未收齐）"));
    for (int i = 2; i <= 8; ++i) {
        QCOMPARE(labelText(page, QStringLiteral("lblProbeOffline_%1").arg(i)), QStringLiteral("未收到"));
        QCOMPARE(labelText(page, QStringLiteral("lblProbeFire_%1").arg(i)), QStringLiteral("——"));
        QCOMPARE(labelText(page, QStringLiteral("lblTemp_%1").arg(i)), QStringLiteral("——"));
        rx->handleCanUdp(frame(i), a);
    }
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("2级火警（待一致）"));
    QCOMPARE(labelText(page, "lblAgentLeak"), QStringLiteral("待一致"));
    rx->handleCanUdp(frame(1), a);
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("正常"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblCO_1"), QStringLiteral("0"));

    // An invalid frame cannot switch the source or invalidate fresh readings.
    rx->handleCanUdp(frame(0), b);
    rx->handleCanUdp(frame(2).left(12), b);
    QCOMPARE(labelText(page, "lblSourceIP"), a);
    QCOMPARE(labelText(page, "lblProbeOffline_1"), QStringLiteral("正常"));
    auto offline = frame(2);
    offline[12] = 0x3e;
    rx->handleCanUdp(offline, b);
    QCOMPARE(labelText(page, "lblSourceIP"), b);
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "lblProbeOffline_1"), QStringLiteral("未收到"));
    QCOMPARE(labelText(page, "lblProbeOffline_2"), QStringLiteral("离线"));
    QCOMPARE(labelText(page, "lblTemp_2"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "lblCO_2"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "lblProbeFire_2"), QStringLiteral("火警"));
    QCOMPARE(labelText(page, "lblProbeTempFault_2"), QStringLiteral("故障"));
    QCOMPARE(labelText(page, "lblProbeSmokeFault_2"), QStringLiteral("故障"));
    QCOMPARE(labelText(page, "lblProbeCoFault_2"), QStringLiteral("故障"));
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("未收齐"));
}

void CanMonitorTest::listenerRetryAndRecovery()
{
    QUdpSocket blocker;
    QVERIFY(blocker.bind(QHostAddress::Any, 0, QUdpSocket::DontShareAddress));
    const quint16 port = blocker.localPort();
    LocalNetworkSettings settings;
    settings.canRxAddress = QStringLiteral("127.0.0.1");
    settings.canRxPort = port;
    settings.canTimeoutSec = 1;
    QVERIFY(ConfigManager::saveNetworkSettings(settings).isEmpty());
    ConfigManager::instance()->loadSettings();

    MainController controller;
    canreceiverwidget page(controller);
    auto *start = page.findChild<QPushButton *>("pushButton_startMonitor");
    auto *stop = page.findChild<QPushButton *>("pushButton_stopMonitor");
    auto *status = page.findChild<QLabel *>("label_status");
    QVERIFY(start && stop && status);
    auto *network = controller.networkManager();
    start->click();
    QVERIFY(!network->isListeningCan());
    QVERIFY(status->text().contains(QStringLiteral("监听启动失败")));
    QCOMPARE(status->property("tone").toString(), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("未监听"));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(network->findChildren<QUdpSocket *>().isEmpty());

    blocker.close();
    start->click();
    QVERIFY(network->isListeningCan());
    QCOMPARE(status->text(), QStringLiteral("已开始监控"));
    QCOMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("等待CAN数据"));
    QUdpSocket sender;
    QVERIFY(sender.bind(QHostAddress::LocalHost, 0));
    QCOMPARE(sender.writeDatagram(frame(1), QHostAddress::LocalHost, port), qint64(13));
    QTRY_COMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblSourceIP"), settings.canRxAddress);
    QCOMPARE(labelText(page, "label_lifesignal"), QStringLiteral("7"));
    start->click();
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    stop->click();
    QVERIFY(!network->isListeningCan());
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("——"));
    start->click();
    QCOMPARE(sender.writeDatagram(frame(2), QHostAddress::LocalHost, port), qint64(13));
    QTRY_COMPARE(labelText(page, "lblTemp_2"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblProbeOffline_1"), QStringLiteral("未收到"));

    QTRY_COMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("等待CAN数据"));
    QCOMPARE(labelText(page, "lblSourceIP"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "lblTemp_2"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "label_lifesignal"), QStringLiteral("——"));
    QCOMPARE(sender.writeDatagram(frame(3), QHostAddress::LocalHost, port), qint64(13));
    QTRY_COMPARE(labelText(page, "lblTemp_3"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblProbeOffline_2"), QStringLiteral("未收到"));
    for (int i = 1; i <= 8; ++i)
        QCOMPARE(sender.writeDatagram(frame(i), QHostAddress::LocalHost, port), qint64(13));
    QTRY_COMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("已接收CAN数据"));
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("正常"));
    stop->click();
}

QTEST_MAIN(CanMonitorTest)
#include "monitor_test.moc"
