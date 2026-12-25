#include "canreceiverwidget.h"
#include "configmanager.h"

#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

namespace {
struct ControlledReceiver : CanReceiver {
    qint64 now = 0;
    qint64 elapsedMs() const override { return now; }
    using CanReceiver::scheduledTimerMs;
};

QByteArray frame(int probe)
{
    QByteArray data = QByteArray::fromHex("a818ff301d01000028000a0700");
    data[5] = char(probe);
    return data;
}

QString labelText(const QWidget &page, const QString &name)
{
    const auto *label = page.findChild<QLabel *>(name);
    return label ? label->text() : QString();
}

QString labelTone(const QWidget &page, const QString &name)
{
    const auto *label = page.findChild<QLabel *>(name);
    return label ? label->property("tone").toString() : QString();
}

void applyNetworkSettings(const LocalNetworkSettings &settings)
{
    QVERIFY(ConfigManager::saveNetworkSettings(settings).isEmpty());
    ConfigManager::instance()->loadSettings();
}
}

class CanMonitorTest : public QObject
{
    Q_OBJECT

    QTemporaryDir settingsDir;
    LocalNetworkSettings baselineSettings;

private slots:
    void initTestCase()
    {
        QVERIFY(settingsDir.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
        baselineSettings = LocalNetworkSettings{};
        baselineSettings.canTimeoutSec = 1;
        applyNetworkSettings(baselineSettings);
    }

    void init()
    {
        applyNetworkSettings(baselineSettings);
    }

    void cleanup()
    {
        applyNetworkSettings(baselineSettings);
    }

    void cleanupTestCase()
    {
        applyNetworkSettings(LocalNetworkSettings{});
    }

    void canRotationAtMinimumTimeout();
    void defaultThreeSecondTimeout();
    void widgetPartialTimeoutAndTones();
    void commonBooleanFieldsTable();
    void confirmedOfflinePreservesFaults();
    void sysAlarmConfirmedAndPrecedence();
    void endToEndUdpFilteringAndSourceSwitch();
    void dualInstanceConflictRetryAndSocketError();
    void controllerSocketErrorResetsSessionWithoutWidget();
};

void CanMonitorTest::canRotationAtMinimumTimeout()
{
    // Drive the actual production clock boundary without wall-clock sleeps.
    ControlledReceiver rx;
    CanMonitorSnapshot snap;
    int offline = 0;
    connect(&rx, &CanReceiver::signalCanOffline, this, [&]{ ++offline; });
    connect(&rx, &CanReceiver::signalUpdateCanUi, this,
            [&](const CanMonitorSnapshot &s) { snap = s; });

    auto send = [&](int step) {
        rx.now = step * 200;
        CanProbePacket pkt{};
        pkt.probeIndex = quint8(1 + step % 8);
        rx.updateFromPacket(pkt, QStringLiteral("192.0.2.1"));
    };

    for (int i = 0; i < 24; ++i) {
        send(i);
        QCOMPARE(snap.receivedMask, quint8(i < 7 ? (1u << (i + 1)) - 1 : 0xff));
        QCOMPARE(snap.expiredMask, quint8(0));
        QCOMPARE(snap.commonConfirmed, i >= 7);
        QCOMPARE(snap.allReceived(), i >= 7);
        // Oldest probe expires at oldestSeen + 2000 ms; link expires at now + 1000 ms.
        const int expectedMs = i < 6 ? 1000 : (i == 6 ? 800 : 600);
        QCOMPARE(rx.scheduledTimerMs(), expectedMs);
    }

    // Keep the link alive, but omit probe 2 for a full rotation + slack.
    send(24);
    send(26);
    // Probe 2 was last seen at 3400 ms; with latest at 5200 ms, next deadline is 5400 ms (200 ms).
    QCOMPARE(rx.scheduledTimerMs(), 200);
    rx.now = 5399;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QVERIFY(snap.commonConfirmed);
    QCOMPARE(rx.scheduledTimerMs(), 1);
    rx.now = 5400;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QCOMPARE(snap.receivedMask, quint8(0xfd));
    QCOMPARE(snap.expiredMask, quint8(2));
    QVERIFY(snap.isProbeExpired(1));
    QVERIFY(!snap.hasProbe(1));
    // Next expiring probe is probe 4 (last seen at 3800 ms -> expires at 5800 ms).
    QCOMPARE(rx.scheduledTimerMs(), 400);

    for (int i = 27; i <= 32; ++i)
        send(i);
    QCOMPARE(snap.receivedMask, quint8(0xfd));
    QCOMPARE(snap.expiredMask, quint8(2));
    QVERIFY(!snap.commonConfirmed);
    QCOMPARE(offline, 0);

    // Probe 2 reporting again clears m_expired bit 1 and restores confirmation.
    send(33);
    QCOMPARE(snap.receivedMask, quint8(0xff));
    QCOMPARE(snap.expiredMask, quint8(0));
    QVERIFY(!snap.isProbeExpired(1));
    QVERIFY(snap.commonConfirmed);

    rx.now += 999;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QCOMPARE(offline, 0);
    QCOMPARE(rx.scheduledTimerMs(), 1);
    rx.now += 1;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QCOMPARE(offline, 1);
    QCOMPARE(rx.scheduledTimerMs(), -1);

    send(39);
    QCOMPARE(snap.receivedMask, quint8(0x80));
    QCOMPARE(snap.expiredMask, quint8(0));
    QVERIFY(!snap.commonConfirmed);

    // A new frame can beat the timer after the event loop was busy.
    send(44);
    QCOMPARE(offline, 2);
    QCOMPARE(snap.receivedMask, quint8(0x10));
    QCOMPARE(rx.scheduledTimerMs(), 1000);
}

void CanMonitorTest::defaultThreeSecondTimeout()
{
    // Verify default 3 s setting uses 3000 ms (not the 2000 ms floor).
    LocalNetworkSettings defaults;
    QCOMPARE(defaults.canTimeoutSec, 3);
    applyNetworkSettings(defaults);

    ControlledReceiver rx;
    CanMonitorSnapshot snap;
    int offline = 0;
    connect(&rx, &CanReceiver::signalCanOffline, this, [&]{ ++offline; });
    connect(&rx, &CanReceiver::signalUpdateCanUi, this,
            [&](const CanMonitorSnapshot &s) { snap = s; });

    for (int i = 0; i < 8; ++i) {
        rx.now = i * 200;
        CanProbePacket pkt{};
        pkt.probeIndex = quint8(i + 1);
        rx.updateFromPacket(pkt, QStringLiteral("192.0.2.1"));
    }
    QVERIFY(snap.commonConfirmed);
    // Probe 1 last seen at 0 ms (expires at 3000 ms); probe 8 at 1400 ms (link expires at 4400 ms).
    QCOMPARE(rx.scheduledTimerMs(), 1600);

    // Advance past 2000 ms floor while keeping link alive with probe 8.
    rx.now = 2200;
    CanProbePacket p8{};
    p8.probeIndex = 8;
    rx.updateFromPacket(p8, QStringLiteral("192.0.2.1"));
    QCOMPARE(snap.receivedMask, quint8(0xff));
    QCOMPARE(snap.expiredMask, quint8(0));
    QVERIFY(snap.commonConfirmed);
    QCOMPARE(rx.scheduledTimerMs(), 800);

    rx.now = 2999;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QVERIFY(snap.commonConfirmed);
    QCOMPARE(snap.expiredMask, quint8(0));
    QCOMPARE(rx.scheduledTimerMs(), 1);

    rx.now = 3000;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QCOMPARE(snap.receivedMask, quint8(0xfe));
    QCOMPARE(snap.expiredMask, quint8(1));
    QVERIFY(!snap.commonConfirmed);
    QCOMPARE(offline, 0);
    // Probe 2 last seen at 200 ms -> expires at 3200 ms (200 ms from now).
    QCOMPARE(rx.scheduledTimerMs(), 200);

    // Probe 8 was updated at 2200 ms -> default 3 s link timeout expires at 5200 ms.
    rx.now = 5199;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QCOMPARE(snap.receivedMask, quint8(0x80));
    QCOMPARE(snap.expiredMask, quint8(0x7f));
    QCOMPARE(offline, 0);
    QCOMPARE(rx.scheduledTimerMs(), 1);

    rx.now = 5200;
    QVERIFY(QMetaObject::invokeMethod(&rx, "checkCanLink", Qt::DirectConnection));
    QCOMPARE(offline, 1);
    QCOMPARE(rx.scheduledTimerMs(), -1);
}

void CanMonitorTest::widgetPartialTimeoutAndTones()
{
    QUdpSocket probe;
    QVERIFY(probe.bind(QHostAddress::Any, 0, QUdpSocket::DontShareAddress));
    const quint16 port = probe.localPort();
    probe.close();

    LocalNetworkSettings settings;
    settings.canRxAddress = QStringLiteral("127.0.0.1");
    settings.canRxPort = port;
    settings.canTimeoutSec = 1;
    applyNetworkSettings(settings);

    MainController controller;
    canreceiverwidget page(controller);

    // Initial unmonitored state and tones.
    QCOMPARE(labelText(page, "label_status"), QStringLiteral("■ 尚未开始监控"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("■ 未监控"));
    QCOMPARE(labelTone(page, "label_CANtoUDP"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "lblSwVersion"), QStringLiteral("——"));
    QCOMPARE(labelTone(page, "lblSwVersion"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "lblSourceIP"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "label_lifesignal"), QStringLiteral("——"));
    for (int i = 1; i <= 8; ++i) {
        QCOMPARE(labelText(page, QStringLiteral("lblTemp_%1").arg(i)), QStringLiteral("——"));
        QCOMPARE(labelTone(page, QStringLiteral("lblTemp_%1").arg(i)), QStringLiteral("muted"));
        QCOMPARE(labelText(page, QStringLiteral("lblProbeOffline_%1").arg(i)), QStringLiteral("——"));
        QCOMPARE(labelTone(page, QStringLiteral("lblProbeOffline_%1").arg(i)), QStringLiteral("muted"));
    }
    bool foundTempHeader = false, foundCoHeader = false;
    for (auto *lbl : page.findChildren<QLabel *>()) {
        if (lbl->property("detectorHeading").toBool()) {
            foundTempHeader |= lbl->text() == QStringLiteral("温度 (℃)");
            foundCoHeader |= lbl->text() == QStringLiteral("CO (ppm)");
        }
    }
    QVERIFY(foundTempHeader);
    QVERIFY(foundCoHeader);

    auto *start = page.findChild<QPushButton *>("pushButton_startMonitor");
    QVERIFY(start);
    QVERIFY(!page.findChild<QPushButton *>("pushButton_stopMonitor"));
    QCOMPARE(start->text(), QStringLiteral("开始监听"));
    QVERIFY(start->isEnabled());
    const QSize idleSize = start->size();
    start->click();
    QVERIFY(start->isEnabled());
    QCOMPARE(start->text(), QStringLiteral("停止监听"));
    QCOMPARE(start->size(), idleSize);
    QCOMPARE(labelText(page, "label_status"), QStringLiteral("● 监听中"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("ok"));

    // Partial receipt (1/8) with alarm bit set.
    auto *rx = controller.m_canReceiver;
    const QString a = QStringLiteral("127.0.0.1");
    auto alarm = frame(1);
    alarm[6] = 0x40;
    alarm[7] = char(0x80);
    alarm[8] = 69;
    alarm[9] = 5;
    rx->handleCanUdp(alarm, a);
    QCOMPARE(labelText(page, "lblSwVersion"), QStringLiteral("1.0"));
    QCOMPARE(labelTone(page, "lblSwVersion"), QStringLiteral("normal"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("29"));
    QCOMPARE(labelTone(page, "lblTemp_1"), QStringLiteral("normal"));
    QCOMPARE(labelText(page, "lblCO_1"), QStringLiteral("50"));
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("▲ 火警（未收齐）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState1"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblAgentLeak"), QStringLiteral("未收齐"));
    QCOMPARE(labelTone(page, "lblAgentLeak"), QStringLiteral("warning"));
    QCOMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("▲ 已接收，公共状态未收齐"));
    QCOMPARE(labelTone(page, "label_CANtoUDP"), QStringLiteral("warning"));
    for (int i = 2; i <= 8; ++i) {
        QCOMPARE(labelText(page, QStringLiteral("lblProbeOffline_%1").arg(i)), QStringLiteral("未收到"));
        QCOMPARE(labelTone(page, QStringLiteral("lblProbeOffline_%1").arg(i)), QStringLiteral("muted"));
        QCOMPARE(labelText(page, QStringLiteral("lblProbeFire_%1").arg(i)), QStringLiteral("——"));
        QCOMPARE(labelText(page, QStringLiteral("lblTemp_%1").arg(i)), QStringLiteral("——"));
        rx->handleCanUdp(frame(i), a);
    }

    // All 8 received with disagreement on common status.
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("▲ 2级火警（待一致）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblAgentLeak"), QStringLiteral("待一致"));
    QCOMPARE(labelTone(page, "lblAgentLeak"), QStringLiteral("warning"));
    QCOMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("▲ 已接收，公共状态待一致"));
    QCOMPARE(labelTone(page, "label_CANtoUDP"), QStringLiteral("warning"));

    // All 8 agree -> normal confirmed.
    rx->handleCanUdp(frame(1), a);
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("正常"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("normal"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblCO_1"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("● 已接收 CAN 数据"));
    QCOMPARE(labelTone(page, "label_CANtoUDP"), QStringLiteral("ok"));

    // Single-probe timeout rendering and tones via updateUi with CanMonitorSnapshot.
    CanMonitorSnapshot timeoutSnap;
    timeoutSnap.sourceIp = a;
    timeoutSnap.receivedMask = 0xfd;
    timeoutSnap.expiredMask = 0x02;
    timeoutSnap.commonConfirmed = false;
    timeoutSnap.packet.swVersion = 1.0f;
    timeoutSnap.packet.heartbeat = 7;
    page.updateUi(timeoutSnap);
    QCOMPARE(labelText(page, "lblProbeOffline_2"), QStringLiteral("超时"));
    QCOMPARE(labelTone(page, "lblProbeOffline_2"), QStringLiteral("warning"));
    QCOMPARE(labelText(page, "lblTemp_2"), QStringLiteral("——"));
    QCOMPARE(labelTone(page, "lblTemp_2"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "lblCO_2"), QStringLiteral("——"));
    QCOMPARE(labelTone(page, "lblCO_2"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "lblProbeFire_2"), QStringLiteral("——"));
    QCOMPARE(labelTone(page, "lblProbeFire_2"), QStringLiteral("muted"));
    for (int i : {1, 3, 4, 5, 6, 7, 8}) {
        QCOMPARE(labelText(page, QStringLiteral("lblProbeOffline_%1").arg(i)), QStringLiteral("正常"));
        QCOMPARE(labelTone(page, QStringLiteral("lblProbeOffline_%1").arg(i)), QStringLiteral("normal"));
    }
    QCOMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("▲ 已接收，公共状态未收齐"));
    QCOMPARE(labelTone(page, "label_CANtoUDP"), QStringLiteral("warning"));

    start->click();
    QVERIFY(start->isEnabled());
    QCOMPARE(start->text(), QStringLiteral("开始监听"));
}

void CanMonitorTest::commonBooleanFieldsTable()
{
    struct FieldCase {
        const char *labelName;
        const char *alarmText;
        const char *siblingName;
        int byteOffset;
        quint8 mask;
    };
    const FieldCase cases[] = {
        {"lblAgentLeak",             "泄漏", "lblSysAlarmState1", 6,  0x20},
        {"lblDiverterValve",         "启动", "lblSysAlarmState1", 6,  0x10},
        {"lblTempSensorFaultCommon", "故障", "lblSysAlarmState1", 6,  0x08},
        {"lblCoSensorFaultCommon",   "故障", "lblSysAlarmState1", 6,  0x04},
        {"lblSmokeSensorFaultCommon","故障", "lblSysAlarmState1", 6,  0x02},
        {"lblProbeOfflineCommon",    "离线", "lblSysAlarmState1", 7,  0x20},
        {"lblValveStartedCommon",    "启动", "lblSysAlarmState1", 7,  0x04},
        {"lblBmsOffline",            "离线", "lblSysAlarmState1", 12, 0x01},
    };

    for (const auto &c : cases) {
        MainController controller;
        canreceiverwidget page(controller);
        auto *rx = controller.m_canReceiver;
        const QString src = QStringLiteral("192.0.2.10");

        // 7 normal frames + 1 frame with the single common boolean set -> pending / disagree.
        for (int i = 1; i <= 7; ++i)
            rx->handleCanUdp(frame(i), src);
        auto setFrame = frame(8);
        setFrame[c.byteOffset] = char(quint8(setFrame[c.byteOffset]) | c.mask);
        rx->handleCanUdp(setFrame, src);

        QCOMPARE(labelText(page, QString::fromLatin1(c.labelName)),
                 QStringLiteral("▲ %1（待一致）").arg(QString::fromUtf8(c.alarmText)));
        QCOMPARE(labelTone(page, QString::fromLatin1(c.labelName)), QStringLiteral("danger"));
        QCOMPARE(labelText(page, QString::fromLatin1(c.siblingName)), QStringLiteral("待一致"));
        QCOMPARE(labelTone(page, QString::fromLatin1(c.siblingName)), QStringLiteral("warning"));

        // All 8 frames set -> confirmed alarm + confirmed normal sibling.
        for (int i = 1; i <= 7; ++i) {
            auto f = frame(i);
            f[c.byteOffset] = char(quint8(f[c.byteOffset]) | c.mask);
            rx->handleCanUdp(f, src);
        }
        QCOMPARE(labelText(page, QString::fromLatin1(c.labelName)),
                 QStringLiteral("▲ ") + QString::fromUtf8(c.alarmText));
        QCOMPARE(labelTone(page, QString::fromLatin1(c.labelName)), QStringLiteral("danger"));
        QCOMPARE(labelText(page, QString::fromLatin1(c.siblingName)), QStringLiteral("正常"));
        QCOMPARE(labelTone(page, QString::fromLatin1(c.siblingName)), QStringLiteral("normal"));
    }
}

void CanMonitorTest::confirmedOfflinePreservesFaults()
{
    MainController controller;
    canreceiverwidget page(controller);
    auto *rx = controller.m_canReceiver;
    const QString src = QStringLiteral("192.0.2.2");

    auto assertProbe2OfflinePreservesFaults = [&]() {
        QCOMPARE(labelText(page, "lblProbeOffline_2"), QStringLiteral("▲ 离线"));
        QCOMPARE(labelTone(page, "lblProbeOffline_2"), QStringLiteral("danger"));
        QCOMPARE(labelText(page, "lblTemp_2"), QStringLiteral("——"));
        QCOMPARE(labelTone(page, "lblTemp_2"), QStringLiteral("muted"));
        QCOMPARE(labelText(page, "lblCO_2"), QStringLiteral("——"));
        QCOMPARE(labelTone(page, "lblCO_2"), QStringLiteral("muted"));
        QCOMPARE(labelText(page, "lblProbeFire_2"), QStringLiteral("▲ 火警"));
        QCOMPARE(labelTone(page, "lblProbeFire_2"), QStringLiteral("danger"));
        QCOMPARE(labelText(page, "lblProbeTempFault_2"), QStringLiteral("▲ 故障"));
        QCOMPARE(labelTone(page, "lblProbeTempFault_2"), QStringLiteral("danger"));
        QCOMPARE(labelText(page, "lblProbeSmokeFault_2"), QStringLiteral("▲ 故障"));
        QCOMPARE(labelTone(page, "lblProbeSmokeFault_2"), QStringLiteral("danger"));
        QCOMPARE(labelText(page, "lblProbeCoFault_2"), QStringLiteral("▲ 故障"));
        QCOMPARE(labelTone(page, "lblProbeCoFault_2"), QStringLiteral("danger"));
    };

    auto makeOfflineFrame = [](int i, quint8 b1, bool withProbe2Faults) {
        auto f = frame(i);
        f[7] = char(b1);
        if (withProbe2Faults) {
            f[8] = 69;    // cached temp 29 -> must be hidden when offline
            f[9] = 5;     // cached CO 50 -> must be hidden when offline
            f[12] = 0x3e; // fire + offline + temp/co/smoke faults
        }
        return f;
    };

    // Unconfirmed partial (2/8): explicit probe offline must hide temp/CO and preserve faults.
    rx->handleCanUdp(makeOfflineFrame(1, 0x20, false), src);
    rx->handleCanUdp(makeOfflineFrame(2, 0x20, true), src);
    QCOMPARE(labelText(page, "lblProbeOfflineCommon"), QStringLiteral("▲ 离线（未收齐）"));
    QCOMPARE(labelTone(page, "lblProbeOfflineCommon"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("未收齐"));
    QCOMPARE(labelTone(page, "lblSysAlarmState1"), QStringLiteral("warning"));
    assertProbe2OfflinePreservesFaults();

    // Unconfirmed disagree (8/8 待一致): probe 8 disagrees on probeOfflineCommon.
    for (int i = 3; i <= 7; ++i)
        rx->handleCanUdp(makeOfflineFrame(i, 0x20, false), src);
    rx->handleCanUdp(makeOfflineFrame(8, 0x00, false), src);
    QCOMPARE(labelText(page, "lblProbeOfflineCommon"), QStringLiteral("▲ 离线（待一致）"));
    QCOMPARE(labelTone(page, "lblProbeOfflineCommon"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("待一致"));
    QCOMPARE(labelTone(page, "lblSysAlarmState1"), QStringLiteral("warning"));
    assertProbe2OfflinePreservesFaults();

    // Confirmed (8/8 consistent): probeOfflineCommon agrees across all 8 frames.
    rx->handleCanUdp(makeOfflineFrame(8, 0x20, false), src);
    QCOMPARE(labelText(page, "lblProbeOfflineCommon"), QStringLiteral("▲ 离线"));
    QCOMPARE(labelTone(page, "lblProbeOfflineCommon"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("正常"));
    QCOMPARE(labelTone(page, "lblSysAlarmState1"), QStringLiteral("normal"));
    QCOMPARE(labelText(page, "lblProbeOffline_1"), QStringLiteral("正常"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    assertProbe2OfflinePreservesFaults();
}

void CanMonitorTest::sysAlarmConfirmedAndPrecedence()
{
    MainController controller;
    canreceiverwidget page(controller);
    auto *rx = controller.m_canReceiver;

    // Order A: L1 first, then L2, then remaining L1 -> L2 must win regardless of arrival order.
    const QString srcA = QStringLiteral("192.0.2.3");
    auto l1 = frame(1);
    l1[7] = 0x40;
    rx->handleCanUdp(l1, srcA);
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("▲ 1级火警（未收齐）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));

    auto l2 = frame(2);
    l2[7] = char(0x80);
    rx->handleCanUdp(l2, srcA);
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("▲ 2级火警（未收齐）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));

    for (int i = 3; i <= 8; ++i) {
        auto f = frame(i);
        f[7] = 0x40;
        rx->handleCanUdp(f, srcA);
    }
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("▲ 2级火警（待一致）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));

    // Order B: L2 first, then L1 on a new source -> L2 still wins over L1.
    const QString srcB = QStringLiteral("192.0.2.4");
    auto b1 = frame(1);
    b1[7] = char(0x80);
    rx->handleCanUdp(b1, srcB);
    for (int i = 2; i <= 8; ++i) {
        auto f = frame(i);
        f[7] = 0x40;
        rx->handleCanUdp(f, srcB);
    }
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("▲ 2级火警（待一致）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));

    // Confirmed non-zero sysAlarmState1=1 ("火警") and sysAlarmState2=1 ("1级火警").
    for (int i = 1; i <= 8; ++i) {
        auto f = frame(i);
        f[6] = 0x40;
        f[7] = 0x40;
        rx->handleCanUdp(f, srcB);
    }
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("▲ 火警"));
    QCOMPARE(labelTone(page, "lblSysAlarmState1"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("▲ 1级火警"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));

    // Confirmed sysAlarmState1=0 ("正常") and sysAlarmState2=2 ("2级火警").
    for (int i = 1; i <= 8; ++i) {
        auto f = frame(i);
        f[6] = 0x00;
        f[7] = char(0x80);
        rx->handleCanUdp(f, srcB);
    }
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("正常"));
    QCOMPARE(labelTone(page, "lblSysAlarmState1"), QStringLiteral("normal"));
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("▲ 2级火警"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));
}

void CanMonitorTest::endToEndUdpFilteringAndSourceSwitch()
{
    QUdpSocket probe;
    QVERIFY(probe.bind(QHostAddress::Any, 0, QUdpSocket::DontShareAddress));
    const quint16 port = probe.localPort();
    probe.close();

    // First verify disallowed source IP is dropped by MainController over real UDP.
    LocalNetworkSettings settings;
    settings.canRxAddress = QStringLiteral("127.0.0.2");
    settings.canRxPort = port;
    settings.canTimeoutSec = 1;
    applyNetworkSettings(settings);

    MainController controller;
    canreceiverwidget page(controller);
    auto *start = page.findChild<QPushButton *>("pushButton_startMonitor");
    QVERIFY(start);
    start->click();
    QVERIFY(controller.networkManager()->isListeningCan());

    QUdpSocket sender;
    QVERIFY(sender.bind(QHostAddress::LocalHost, 0));
    QCOMPARE(sender.writeDatagram(frame(1), QHostAddress::LocalHost, port), qint64(13));
    QTest::qWait(150);
    QCOMPARE(labelText(page, "lblSourceIP"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("——"));
    start->click();
    QCOMPARE(start->text(), QStringLiteral("开始监听"));

    // Reconfigure to allow LocalHost and verify invalid frames do not corrupt valid readings.
    settings.canRxAddress = QStringLiteral("127.0.0.1");
    applyNetworkSettings(settings);
    start->click();
    QVERIFY(controller.networkManager()->isListeningCan());
    auto src1 = frame(1);
    src1[6] = 0x60; // sysAlarmState1=1 ("火警") + agentLeak=true
    QCOMPARE(sender.writeDatagram(src1, QHostAddress::LocalHost, port), qint64(13));
    QTRY_COMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblSourceIP"), QStringLiteral("127.0.0.1"));
    QCOMPARE(labelText(page, "lblSwVersion"), QStringLiteral("1.0"));
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("▲ 火警（未收齐）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState1"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblAgentLeak"), QStringLiteral("▲ 泄漏（未收齐）"));
    QCOMPARE(labelTone(page, "lblAgentLeak"), QStringLiteral("danger"));

    // Send truncated 12-byte frame and out-of-range probe 0 frame over real UDP.
    QCOMPARE(sender.writeDatagram(frame(2).left(12), QHostAddress::LocalHost, port), qint64(12));
    QCOMPARE(sender.writeDatagram(frame(0), QHostAddress::LocalHost, port), qint64(13));
    QTest::qWait(120);
    // Invalid frames from a different source must not reset the active source or readings.
    auto badId = frame(2);
    badId[1] = 0x19;
    controller.m_canReceiver->handleCanUdp(frame(2).left(12), QStringLiteral("192.0.2.99"));
    controller.m_canReceiver->handleCanUdp(frame(0), QStringLiteral("192.0.2.99"));
    controller.m_canReceiver->handleCanUdp(badId, QStringLiteral("192.0.2.99"));
    QCOMPARE(labelText(page, "lblSourceIP"), QStringLiteral("127.0.0.1"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblProbeOffline_1"), QStringLiteral("正常"));
    QCOMPARE(labelText(page, "lblProbeOffline_2"), QStringLiteral("未收到"));
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("▲ 火警（未收齐）"));
    QCOMPARE(labelText(page, "lblAgentLeak"), QStringLiteral("▲ 泄漏（未收齐）"));

    // Switching source clears old probe 1 reading and prior common alarm labels immediately (at receiver entry).
    controller.m_canReceiver->handleCanUdp(frame(2), QStringLiteral("192.0.2.2"));
    QCOMPARE(labelText(page, "lblSourceIP"), QStringLiteral("192.0.2.2"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "lblProbeOffline_1"), QStringLiteral("未收到"));
    QCOMPARE(labelText(page, "lblTemp_2"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("未收齐"));
    QCOMPARE(labelTone(page, "lblSysAlarmState1"), QStringLiteral("warning"));
    QCOMPARE(labelText(page, "lblAgentLeak"), QStringLiteral("未收齐"));
    QCOMPARE(labelTone(page, "lblAgentLeak"), QStringLiteral("warning"));
    start->click();
    QCOMPARE(start->text(), QStringLiteral("开始监听"));
}

void CanMonitorTest::dualInstanceConflictRetryAndSocketError()
{
    QUdpSocket probe;
    QVERIFY(probe.bind(QHostAddress::Any, 0, QUdpSocket::DontShareAddress));
    const quint16 port = probe.localPort();
    probe.close();

    LocalNetworkSettings settings;
    settings.canRxAddress = QStringLiteral("127.0.0.1");
    settings.canRxPort = port;
    settings.canTimeoutSec = 1;
    applyNetworkSettings(settings);

    // Dual-instance conflict using production DontShareAddress binding.
    MainController first;
    QVERIFY(first.startCanMonitoring());
    QVERIFY(first.networkManager()->isListeningCan());

    MainController controller;
    canreceiverwidget page(controller);
    auto *start = page.findChild<QPushButton *>("pushButton_startMonitor");
    auto *status = page.findChild<QLabel *>("label_status");
    QVERIFY(start && status);
    auto *network = controller.networkManager();

    start->click();
    QVERIFY(!network->isListeningCan());
    QCOMPARE(start->text(), QStringLiteral("开始监听"));
    QVERIFY(status->text().contains(QStringLiteral("监听启动失败")));
    QCOMPARE(status->property("tone").toString(), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("■ 未监听"));
    QCOMPARE(labelTone(page, "label_CANtoUDP"), QStringLiteral("muted"));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(network->findChildren<QUdpSocket *>().isEmpty());

    first.stopCanMonitoring();
    start->click();
    QVERIFY(network->isListeningCan());
    QCOMPARE(status->text(), QStringLiteral("● 监听中"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("ok"));
    QCOMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("■ 等待 CAN 数据"));
    QCOMPARE(labelTone(page, "label_CANtoUDP"), QStringLiteral("muted"));

    QUdpSocket sender;
    QVERIFY(sender.bind(QHostAddress::LocalHost, 0));
    QCOMPARE(sender.writeDatagram(frame(1), QHostAddress::LocalHost, port), qint64(13));
    QTRY_COMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblSourceIP"), settings.canRxAddress);
    QCOMPARE(labelText(page, "label_lifesignal"), QStringLiteral("7"));
    QCOMPARE(labelText(page, "lblSwVersion"), QStringLiteral("1.0"));

    // Controller wasListening branch must preserve current readings.
    QVERIFY(controller.startCanMonitoring());
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblSwVersion"), QStringLiteral("1.0"));
    QCOMPARE(start->text(), QStringLiteral("停止监听"));

    // Runtime socket error tears down socket, clears UI, and allows retry.
    auto *activeSock = network->findChild<QUdpSocket *>();
    QVERIFY(activeSock);
    emit activeSock->errorOccurred(QAbstractSocket::NetworkError);
    QVERIFY(!network->isListeningCan());
    QCOMPARE(start->text(), QStringLiteral("开始监听"));
    QVERIFY(status->text().contains(QStringLiteral("监听异常")));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("■ 未监听"));
    QCOMPARE(labelTone(page, "label_CANtoUDP"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "lblSourceIP"), QStringLiteral("——"));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(network->findChildren<QUdpSocket *>().isEmpty());

    start->click();
    QVERIFY(network->isListeningCan());
    QCOMPARE(sender.writeDatagram(frame(2), QHostAddress::LocalHost, port), qint64(13));
    QTRY_COMPARE(labelText(page, "lblTemp_2"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblProbeOffline_1"), QStringLiteral("未收到"));

    // Real 1 s link timeout clears session and allows 8-probe recovery.
    QTRY_COMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("■ 等待 CAN 数据"));
    QCOMPARE(labelText(page, "lblSourceIP"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "lblTemp_2"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "label_lifesignal"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "lblSwVersion"), QStringLiteral("——"));
    QCOMPARE(sender.writeDatagram(frame(3), QHostAddress::LocalHost, port), qint64(13));
    QTRY_COMPARE(labelText(page, "lblTemp_3"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblProbeOffline_2"), QStringLiteral("未收到"));
    for (int i = 1; i <= 8; ++i)
        QCOMPARE(sender.writeDatagram(frame(i), QHostAddress::LocalHost, port), qint64(13));
    QTRY_COMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("● 已接收 CAN 数据"));
    QCOMPARE(labelTone(page, "label_CANtoUDP"), QStringLiteral("ok"));
    QCOMPARE(labelText(page, "lblSysAlarmState1"), QStringLiteral("正常"));

    // Complete stop state assertions.
    start->click();
    QVERIFY(!network->isListeningCan());
    QCOMPARE(start->text(), QStringLiteral("开始监听"));
    QCOMPARE(status->text(), QStringLiteral("■ 已停止监控"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "label_CANtoUDP"), QStringLiteral("■ 未监控"));
    QCOMPARE(labelTone(page, "label_CANtoUDP"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "lblSourceIP"), QStringLiteral("——"));
    QCOMPARE(labelTone(page, "lblSourceIP"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "label_lifesignal"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "lblSwVersion"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("——"));
}

void CanMonitorTest::controllerSocketErrorResetsSessionWithoutWidget()
{
    QUdpSocket probe;
    QVERIFY(probe.bind(QHostAddress::Any, 0, QUdpSocket::DontShareAddress));
    const quint16 port = probe.localPort();
    probe.close();

    LocalNetworkSettings settings;
    settings.canRxAddress = QStringLiteral("127.0.0.1");
    settings.canRxPort = port;
    settings.canTimeoutSec = 1;
    applyNetworkSettings(settings);

    MainController controller;
    CanMonitorSnapshot snap;
    int offline = 0;
    int listenErrors = 0;
    connect(controller.m_canReceiver, &CanReceiver::signalUpdateCanUi, this,
            [&](const CanMonitorSnapshot &s) { snap = s; });
    connect(controller.m_canReceiver, &CanReceiver::signalCanOffline, this,
            [&] { ++offline; });
    connect(&controller, &MainController::signalCanListenError, this,
            [&](const QString &) { ++listenErrors; });

    // Proof 1: onCanListenError clears CanReceiver session state immediately before any restart.
    QVERIFY(controller.startCanMonitoring());
    QUdpSocket sender;
    QVERIFY(sender.bind(QHostAddress::LocalHost, 0));
    QCOMPARE(sender.writeDatagram(frame(1), QHostAddress::LocalHost, port), qint64(13));
    QTRY_COMPARE(snap.receivedMask, quint8(0x01));
    QCOMPARE(snap.sourceIp, QStringLiteral("127.0.0.1"));

    auto *activeSock = controller.networkManager()->findChild<QUdpSocket *>();
    QVERIFY(activeSock);
    emit activeSock->errorOccurred(QAbstractSocket::NetworkError);
    QVERIFY(!controller.networkManager()->isListeningCan());
    QCOMPARE(listenErrors, 1);

    controller.m_canReceiver->handleCanUdp(frame(2), QStringLiteral("127.0.0.1"));
    QCOMPARE(snap.receivedMask, quint8(0x02));

    // Proof 2: onCanListenError stops m_canTimer so no stale signalCanOffline fires after timeout.
    QVERIFY(controller.startCanMonitoring());
    QCOMPARE(sender.writeDatagram(frame(1), QHostAddress::LocalHost, port), qint64(13));
    QTRY_COMPARE(snap.receivedMask, quint8(0x01));

    activeSock = controller.networkManager()->findChild<QUdpSocket *>();
    QVERIFY(activeSock);
    emit activeSock->errorOccurred(QAbstractSocket::NetworkError);
    QVERIFY(!controller.networkManager()->isListeningCan());
    QCOMPARE(listenErrors, 2);

    QTest::qWait(1150);
    QCOMPARE(offline, 0);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(controller.networkManager()->findChildren<QUdpSocket *>().isEmpty());
}

QTEST_MAIN(CanMonitorTest)
#include "monitor_test.moc"
