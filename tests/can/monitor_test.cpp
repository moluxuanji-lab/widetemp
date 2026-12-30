#include "canreceiverwidget.h"
#include "configmanager.h"
#include "fakedriver.h"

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
    QByteArray data = QByteArray::fromHex("01000028000a0700");
    data[0] = char(probe);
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
    void usbLifecycle();
    void dualChannelPartialFailureRollsBack();
    void routeSwitchStopsMonitoringWithoutError();
    void userStopAndCloseStopMonitoringWithoutError();
    void canTimeoutAppliesImmediately();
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
    MainController controller(nullptr,std::make_unique<FakeDriver>());
    controller.bus->openDevice(0);
    QTRY_VERIFY(controller.bus->deviceOpen());
    controller.bus->openChannel({});
    QTRY_VERIFY(controller.bus->ready());
    canreceiverwidget page(controller);

    auto *hint = page.findChild<QLabel *>("canEmptyHint");
    QVERIFY(hint && !hint->isHidden());
    QVERIFY(hint->text().contains("通道已打开"));

    // Only the graded alarm field belongs in the status panel.
    QVERIFY(!page.findChild<QLabel *>("lblSysAlarmState1"));
    auto *alarmValue = page.findChild<QLabel *>("lblSysAlarmState2");
    QVERIFY(alarmValue && !alarmValue->isHidden());
    QStringList captions;
    for (const auto *label : page.findChildren<QLabel *>()) {
        if (label->text().startsWith(QStringLiteral("系统报警"))) {
            QCOMPARE(label->parentWidget(), alarmValue->parentWidget());
            captions.append(label->text());
        }
    }
    QCOMPARE(captions, QStringList{QStringLiteral("系统报警")});

    // Initial unmonitored state and tones.
    QVERIFY(!page.findChild<QLabel *>("label_CANtoUDP"));
    QCOMPARE(labelText(page, "label_status"), QStringLiteral("■ 尚未开始监听"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "lblSwVersion"), QStringLiteral("——"));
    QCOMPARE(labelTone(page, "lblSwVersion"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "lblCanSource"), QStringLiteral("——"));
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
    const QRect idleGeometry = start->geometry();
    start->click();
    QVERIFY(start->isEnabled());
    QCOMPARE(start->text(), QStringLiteral("停止监听"));
    QCOMPARE(start->geometry(), idleGeometry);
    QVERIFY(!hint->isHidden());
    QCOMPARE(hint->text(), QStringLiteral("正在监听，等待 CAN 数据。"));
    QCOMPARE(labelText(page, "label_status"), QStringLiteral("■ 监听中，等待 CAN 数据"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("muted"));

    // Partial receipt (1/8) with alarm bit set.
    auto *rx = controller.m_canReceiver;
    const QString a = QStringLiteral("127.0.0.1");
    auto alarm = frame(1);
    alarm[1] = 0x40;
    alarm[2] = char(0x80);
    alarm[3] = 69;
    alarm[4] = 5;
    rx->handleFrame(alarm, a);
    QCOMPARE(labelText(page, "lblSwVersion"), QStringLiteral("1.0"));
    QCOMPARE(labelTone(page, "lblSwVersion"), QStringLiteral("normal"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("29"));
    QCOMPARE(labelTone(page, "lblTemp_1"), QStringLiteral("normal"));
    QCOMPARE(labelText(page, "lblCO_1"), QStringLiteral("50"));
    QVERIFY(hint->isHidden());
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("2级火警（未收齐）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblAgentLeak"), QStringLiteral("未收齐"));
    QCOMPARE(labelTone(page, "lblAgentLeak"), QStringLiteral("warning"));
    QCOMPARE(labelText(page, "label_status"), QStringLiteral("已接收，公共状态未收齐"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("warning"));
    for (int i = 2; i <= 8; ++i) {
        QCOMPARE(labelText(page, QStringLiteral("lblProbeOffline_%1").arg(i)), QStringLiteral("未收到"));
        QCOMPARE(labelTone(page, QStringLiteral("lblProbeOffline_%1").arg(i)), QStringLiteral("muted"));
        QCOMPARE(labelText(page, QStringLiteral("lblProbeFire_%1").arg(i)), QStringLiteral("——"));
        QCOMPARE(labelText(page, QStringLiteral("lblTemp_%1").arg(i)), QStringLiteral("——"));
        rx->handleFrame(frame(i), a);
    }

    // All 8 received with disagreement on common status.
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("2级火警（待一致）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblAgentLeak"), QStringLiteral("待一致"));
    QCOMPARE(labelTone(page, "lblAgentLeak"), QStringLiteral("warning"));
    QCOMPARE(labelText(page, "label_status"), QStringLiteral("已接收，公共状态待一致"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("warning"));

    // All 8 agree -> normal confirmed.
    rx->handleFrame(frame(1), a);
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("正常"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("normal"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblCO_1"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "label_status"), QStringLiteral("● 已接收 CAN 数据"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("ok"));

    // A masked slot reports explicit no-sample; raw zero is not -40 C / 0 ppm.
    auto masked = frame(1);
    masked[7] = 0x60; // detNoSample + latched detFire
    rx->handleFrame(masked, a);
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("——"));
    QCOMPARE(labelTone(page, "lblTemp_1"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "lblCO_1"), QStringLiteral("——"));
    QCOMPARE(labelTone(page, "lblCO_1"), QStringLiteral("muted"));
    QCOMPARE(labelText(page, "lblProbeOffline_1"), QStringLiteral("正常"));
    QCOMPARE(labelText(page, "lblProbeFire_1"), QStringLiteral("火警"));
    rx->handleFrame(frame(1), a);
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    QCOMPARE(labelText(page, "lblCO_1"), QStringLiteral("0"));

    // Single-probe timeout rendering and tones via updateUi with CanMonitorSnapshot.
    CanMonitorSnapshot timeoutSnap;
    timeoutSnap.source = a;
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
    QCOMPARE(labelText(page, "label_status"), QStringLiteral("已接收，公共状态未收齐"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("warning"));

    start->click();
    QVERIFY(start->isEnabled());
    QCOMPARE(start->text(), QStringLiteral("开始监听"));
}

void CanMonitorTest::commonBooleanFieldsTable()
{
    struct FieldCase {
        const char *labelName;
        const char *alarmText;
        int byteOffset;
        quint8 mask;
    };
    const FieldCase cases[] = {
        {"lblAgentLeak",             "泄漏", 1,  0x20},
        {"lblDiverterValve",         "启动", 1,  0x10},
        {"lblTempSensorFaultCommon", "故障", 1,  0x08},
        {"lblCoSensorFaultCommon",   "故障", 1,  0x04},
        {"lblSmokeSensorFaultCommon","故障", 1,  0x02},
        {"lblProbeOfflineCommon",    "离线", 2,  0x20},
        {"lblValveStartedCommon",    "启动", 2,  0x04},
        {"lblBmsOffline",            "离线", 7, 0x01},
    };

    for (const auto &c : cases) {
        MainController controller;
        canreceiverwidget page(controller);
        auto *rx = controller.m_canReceiver;
        const QString src = QStringLiteral("192.0.2.10");

        // 7 normal frames + 1 frame with the single common boolean set -> pending / disagree.
        for (int i = 1; i <= 7; ++i)
            rx->handleFrame(frame(i), src);
        auto setFrame = frame(8);
        setFrame[c.byteOffset] = char(quint8(setFrame[c.byteOffset]) | c.mask);
        rx->handleFrame(setFrame, src);

        QCOMPARE(labelText(page, QString::fromLatin1(c.labelName)),
                 QStringLiteral("%1（待一致）").arg(QString::fromUtf8(c.alarmText)));
        QCOMPARE(labelTone(page, QString::fromLatin1(c.labelName)), QStringLiteral("danger"));
        QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("待一致"));
        QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("warning"));

        // All 8 frames set -> confirmed alarm + confirmed normal sibling.
        for (int i = 1; i <= 7; ++i) {
            auto f = frame(i);
            f[c.byteOffset] = char(quint8(f[c.byteOffset]) | c.mask);
            rx->handleFrame(f, src);
        }
        QCOMPARE(labelText(page, QString::fromLatin1(c.labelName)),
                 QString::fromUtf8(c.alarmText));
        QCOMPARE(labelTone(page, QString::fromLatin1(c.labelName)), QStringLiteral("danger"));
        QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("正常"));
        QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("normal"));
    }
}

void CanMonitorTest::confirmedOfflinePreservesFaults()
{
    MainController controller;
    canreceiverwidget page(controller);
    auto *rx = controller.m_canReceiver;
    const QString src = QStringLiteral("192.0.2.2");

    auto assertProbe2OfflinePreservesFaults = [&]() {
        QCOMPARE(labelText(page, "lblProbeOffline_2"), QStringLiteral("离线"));
        QCOMPARE(labelTone(page, "lblProbeOffline_2"), QStringLiteral("danger"));
        QCOMPARE(labelText(page, "lblTemp_2"), QStringLiteral("——"));
        QCOMPARE(labelTone(page, "lblTemp_2"), QStringLiteral("muted"));
        QCOMPARE(labelText(page, "lblCO_2"), QStringLiteral("——"));
        QCOMPARE(labelTone(page, "lblCO_2"), QStringLiteral("muted"));
        QCOMPARE(labelText(page, "lblProbeFire_2"), QStringLiteral("火警"));
        QCOMPARE(labelTone(page, "lblProbeFire_2"), QStringLiteral("danger"));
        QCOMPARE(labelText(page, "lblProbeTempFault_2"), QStringLiteral("故障"));
        QCOMPARE(labelTone(page, "lblProbeTempFault_2"), QStringLiteral("danger"));
        QCOMPARE(labelText(page, "lblProbeSmokeFault_2"), QStringLiteral("故障"));
        QCOMPARE(labelTone(page, "lblProbeSmokeFault_2"), QStringLiteral("danger"));
        QCOMPARE(labelText(page, "lblProbeCoFault_2"), QStringLiteral("故障"));
        QCOMPARE(labelTone(page, "lblProbeCoFault_2"), QStringLiteral("danger"));
    };

    auto makeOfflineFrame = [](int i, quint8 b1, bool withProbe2Faults) {
        auto f = frame(i);
        f[2] = char(b1);
        if (withProbe2Faults) {
            f[3] = 69;    // cached temp 29 -> must be hidden when offline
            f[4] = 5;     // cached CO 50 -> must be hidden when offline
            f[7] = 0x3e; // fire + offline + temp/co/smoke faults
        }
        return f;
    };

    // Unconfirmed partial (2/8): explicit probe offline must hide temp/CO and preserve faults.
    rx->handleFrame(makeOfflineFrame(1, 0x20, false), src);
    rx->handleFrame(makeOfflineFrame(2, 0x20, true), src);
    QCOMPARE(labelText(page, "lblProbeOfflineCommon"), QStringLiteral("离线（未收齐）"));
    QCOMPARE(labelTone(page, "lblProbeOfflineCommon"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("未收齐"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("warning"));
    assertProbe2OfflinePreservesFaults();

    // Unconfirmed disagree (8/8 待一致): probe 8 disagrees on probeOfflineCommon.
    for (int i = 3; i <= 7; ++i)
        rx->handleFrame(makeOfflineFrame(i, 0x20, false), src);
    rx->handleFrame(makeOfflineFrame(8, 0x00, false), src);
    QCOMPARE(labelText(page, "lblProbeOfflineCommon"), QStringLiteral("离线（待一致）"));
    QCOMPARE(labelTone(page, "lblProbeOfflineCommon"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("待一致"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("warning"));
    assertProbe2OfflinePreservesFaults();

    // Confirmed (8/8 consistent): probeOfflineCommon agrees across all 8 frames.
    rx->handleFrame(makeOfflineFrame(8, 0x20, false), src);
    QCOMPARE(labelText(page, "lblProbeOfflineCommon"), QStringLiteral("离线"));
    QCOMPARE(labelTone(page, "lblProbeOfflineCommon"), QStringLiteral("danger"));
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("正常"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("normal"));
    QCOMPARE(labelText(page, "lblProbeOffline_1"), QStringLiteral("正常"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));
    assertProbe2OfflinePreservesFaults();
}

void CanMonitorTest::sysAlarmConfirmedAndPrecedence()
{
    MainController controller;
    canreceiverwidget page(controller);
    auto *rx = controller.m_canReceiver;

    CanMonitorSnapshot snapshot;
    connect(rx, &CanReceiver::signalUpdateCanUi, &page,
            [&](const CanMonitorSnapshot &s) { snapshot = s; });

    // Order A: L1 first, then L2, then remaining L1 -> L2 must win regardless of arrival order.
    const QString srcA = QStringLiteral("192.0.2.3");
    auto l1 = frame(1);
    l1[2] = 0x40;
    rx->handleFrame(l1, srcA);
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("1级火警（未收齐）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));

    auto l2 = frame(2);
    l2[2] = char(0x80);
    rx->handleFrame(l2, srcA);
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("2级火警（未收齐）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));

    for (int i = 3; i <= 8; ++i) {
        auto f = frame(i);
        f[2] = 0x40;
        rx->handleFrame(f, srcA);
    }
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("2级火警（待一致）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));

    // Order B: L2 first, then L1 on a new source -> L2 still wins over L1.
    const QString srcB = QStringLiteral("192.0.2.4");
    auto b1 = frame(1);
    b1[2] = char(0x80);
    rx->handleFrame(b1, srcB);
    for (int i = 2; i <= 8; ++i) {
        auto f = frame(i);
        f[2] = 0x40;
        rx->handleFrame(f, srcB);
    }
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("2级火警（待一致）"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));

    // Confirmed non-zero sysAlarmState1=1 ("火警") and sysAlarmState2=1 ("1级火警").
    for (int i = 1; i <= 8; ++i) {
        auto f = frame(i);
        f[1] = 0x40;
        f[2] = 0x40;
        rx->handleFrame(f, srcB);
    }
    QCOMPARE(snapshot.packet.sysAlarmState1, 1);
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("1级火警"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));

    // Confirmed sysAlarmState1=0 ("正常") and sysAlarmState2=2 ("2级火警").
    for (int i = 1; i <= 8; ++i) {
        auto f = frame(i);
        f[1] = 0x00;
        f[2] = char(0x80);
        rx->handleFrame(f, srcB);
    }
    QCOMPARE(snapshot.packet.sysAlarmState1, 0);
    QCOMPARE(labelText(page, "lblSysAlarmState2"), QStringLiteral("2级火警"));
    QCOMPARE(labelTone(page, "lblSysAlarmState2"), QStringLiteral("danger"));
}

void CanMonitorTest::usbLifecycle()
{
    auto driver=std::make_unique<FakeDriver>();
    auto *fake=driver.get();
    MainController controller(nullptr,std::move(driver));
    auto *bus=controller.bus;
    QVERIFY(!controller.startCanMonitoring());
    QVERIFY(!controller.m_canSender->sendTemperature(25));
    fake->failOpen=true;
    bus->openDevice(0);
    QTRY_VERIFY(!bus->busy());
    QVERIFY(!bus->ready());
    fake->failOpen=false;
    bus->openDevice(2);
    QTRY_VERIFY(bus->deviceOpen());
    QVERIFY(!controller.startCanMonitoring());
    bus->openChannel({1,250,true});
    QTRY_VERIFY(bus->ready());
    QVERIFY(!controller.m_canSender->sendTemperature(25));
    QVERIFY(controller.startCanMonitoring());
    QSignalSpy errors(&controller,&MainController::signalCanListenError);
    int frames=0;
    connect(controller.m_canReceiver,&CanReceiver::signalUpdateCanUi,this,[&](const CanMonitorSnapshot &s){
        QCOMPARE(s.source,QStringLiteral("设备 2 · CAN1"));
        QCOMPARE(s.receivedMask,quint8(1));
        ++frames;
    });
    {
        QMutexLocker lock(&fake->mutex);
        fake->incoming={QByteArray(7,0),frame(0),frame(1)};
    }
    QTRY_COMPARE(frames,1);
    fake->disconnected=true;
    QTRY_COMPARE(errors.count(),1);
    QTRY_VERIFY(!bus->busy());
    QVERIFY(!bus->ready());
    fake->disconnected=false;
    bus->openDevice(0);
    QTRY_VERIFY(bus->deviceOpen());
    bus->openChannel({});
    QTRY_VERIFY(bus->writable());
    // A plain lambda counter: QSignalSpy stores signals as QVariants and
    // enum-class args do not round-trip reliably on this MinGW target.
    int heartbeats = 0;
    int encodes = 0;
    bool encodeFailures = 0;
    connect(bus,&CanBus::transmitted,this,[&](CanBus::TxKind kind, bool ok) {
        if (kind == CanBus::TxKind::Heartbeat) {
            QVERIFY(ok);
            ++heartbeats;
        } else {
            ++encodes;
            encodeFailures += !ok;
        }
    });
    QVERIFY(controller.m_canSender->sendTemperature(25));
    QTRY_COMPARE(heartbeats,1);
    QVERIFY(controller.m_canSender->sendTime(2026,12,26,10,20,30));
    QTRY_COMPARE(heartbeats,2);
    {
        QMutexLocker lock(&fake->mutex);
        QCOMPARE(fake->outgoing.size(),2);
        QCOMPARE(fake->outgoing[0].first,0x10fe0000u);
        QCOMPARE(fake->outgoing[0].second.left(5),QByteArray::fromHex("0002004100"));
        QCOMPARE(fake->outgoing[1].first,0x10ff0000u);
        QCOMPARE(fake->outgoing[1].second.left(7),QByteArray::fromHex("07ea0c1a0a141e"));
        for (const auto &tx:fake->outgoing) {
            quint8 checksum=0;
            for (int i=0;i<7;++i) checksum+=quint8(tx.second[i]);
            QCOMPARE(quint8(tx.second[7]),checksum);
        }
    }
    QVERIFY(!bus->encodeDetector(0));
    QVERIFY(!bus->encodeDetector(255));
    QVERIFY(bus->encodeDetector(254));
    // Frame-level arbitration queues a second encode while the first is
    // still waiting out its gaps instead of rejecting it. Both scripts
    // interleave their frames but only one frame is ever in flight.
    QVERIFY(bus->encodeDetector(1));
    QTRY_COMPARE(encodes,2);
    QCOMPARE(encodeFailures,0);
    {
        QMutexLocker lock(&fake->mutex);
        QCOMPARE(fake->outgoing.size(),8);
        // The second script's opener runs inside the first script's gap.
        QCOMPARE(fake->outgoing[2].first,0x50u);
        QCOMPARE(fake->outgoing[3].first,0x50u);
        QCOMPARE(fake->outgoing[4].first,0x4ffu);
        QCOMPARE(fake->outgoing[5].first,0x4ffu);
        QCOMPARE(fake->outgoing[4].second,QByteArray::fromHex("5aff01"));
        QCOMPARE(fake->outgoing[5].second,QByteArray::fromHex("5aff01"));
        // Encode(254) finishes first (queued earlier); encode(1) follows.
        QCOMPARE(fake->outgoing[6].first,0x1a0cf500u);
        QCOMPARE(fake->outgoing[6].second,QByteArray::fromHex("01fe030107000000"));
        QCOMPARE(fake->outgoing[7].first,0x1a0cf500u);
        QCOMPARE(fake->outgoing[7].second,QByteArray::fromHex("0101030107000000"));
    }
    QVERIFY(bus->encodeDetector(2));
    QTRY_COMPARE(encodes, 3); // the third encode script completed
    QCOMPARE(encodeFailures,0);
    {
        QMutexLocker lock(&fake->mutex);
        QCOMPARE(fake->outgoing.size(),11);
        QCOMPARE(fake->outgoing[8].first,0x50u);           // encode(2)
        QCOMPARE(fake->outgoing[9].first,0x4ffu);
        QCOMPARE(fake->outgoing[10].first,0x1a0cf500u);
        QCOMPARE(fake->outgoing[10].second,QByteArray::fromHex("0102030107000000"));
    }
    bus->cancelPending();
    QTRY_COMPARE(encodes, 3); // nothing left to cancel
    bus->close();
    QTRY_VERIFY(!bus->busy());
    QVERIFY(!bus->ready());
}

void CanMonitorTest::dualChannelPartialFailureRollsBack()
{
    auto driver = std::make_unique<FakeDriver>();
    auto *fake = driver.get();
    MainController controller(nullptr, std::move(driver));
    auto *bus = controller.bus;
    fake->failChannelIndex = 1;
    bus->openDevice(0);
    QTRY_VERIFY(bus->deviceOpen());
    bus->startAll({0, 250, false});
    QTRY_VERIFY(!bus->busy());
    QCOMPARE(bus->runningMask(), 0);
    QVERIFY(bus->lastError().contains(QStringLiteral("CAN1")));
    QVERIFY(fake->closeMask.load() & 1);
    QVERIFY(fake->closeMask.load() & 2);

    fake->failChannelIndex = -1;
    fake->closeMask = 0;
    bus->startAll({0, 250, false});
    QTRY_VERIFY(!bus->busy());
    QCOMPARE(bus->runningMask(), 3);
    QVERIFY(bus->lastError().isEmpty());
    QVERIFY(bus->ready());
}

void CanMonitorTest::routeSwitchStopsMonitoringWithoutError()
{
    auto driver = std::make_unique<FakeDriver>();
    auto *fake = driver.get();
    MainController controller(nullptr, std::move(driver));
    auto *bus = controller.bus;
    canreceiverwidget page(controller);
    auto *start = page.findChild<QPushButton *>("pushButton_startMonitor");
    QVERIFY(start);

    bus->openDevice(0);
    QTRY_VERIFY(bus->deviceOpen());
    bus->startAll({0, 250, true});
    QTRY_COMPARE(bus->runningMask(), 3);
    QTRY_VERIFY(bus->ready());
    QCOMPARE(bus->selected(), 0);

    QSignalSpy errors(&controller, &MainController::signalCanListenError);
    QSignalSpy routeChanges(&controller, &MainController::signalCanRouteChanged);

    start->click();
    QCOMPARE(start->text(), QStringLiteral("停止监听"));
    controller.m_canReceiver->handleFrame(frame(1), bus->source());
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("0"));

    // Intentional switch to already-running CAN1 must stop monitoring cleanly
    // without reporting a red "channel closed" error.
    bus->selectChannel(1);
    QTRY_COMPARE(bus->selected(), 1);
    QTRY_VERIFY(bus->ready());
    QCOMPARE(errors.count(), 0);
    QCOMPARE(routeChanges.count(), 1);
    QCOMPARE(start->text(), QStringLiteral("开始监听"));
    QCOMPARE(labelText(page, "lblTemp_1"), QStringLiteral("——"));
    QCOMPARE(labelText(page, "label_status"), QStringLiteral("■ 已切换通道，已停止监听"));
    QVERIFY(!page.findChild<QLabel *>("canEmptyHint")->isHidden());
    QVERIFY(labelText(page, "canEmptyHint").contains("通道已打开"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("muted"));

    // Monitoring resumes normally on CAN1 and real disconnect still reports an error.
    start->click();
    QCOMPARE(start->text(), QStringLiteral("停止监听"));
    fake->disconnected = true;
    QTRY_COMPARE(errors.count(), 1);
    QCOMPARE(routeChanges.count(), 1);
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("danger"));
    QTRY_VERIFY(!bus->busy());
    QVERIFY(!bus->ready());
}

void CanMonitorTest::userStopAndCloseStopMonitoringWithoutError()
{
    auto driver = std::make_unique<FakeDriver>();
    auto *fake = driver.get();
    MainController controller(nullptr, std::move(driver));
    auto *bus = controller.bus;
    canreceiverwidget page(controller);
    auto *start = page.findChild<QPushButton *>("pushButton_startMonitor");
    QVERIFY(start);

    QSignalSpy errors(&controller, &MainController::signalCanListenError);
    QSignalSpy routeChanges(&controller, &MainController::signalCanRouteChanged);
    QSignalSpy userStops(&controller, &MainController::signalCanStopped);

    // 1. User stops the sole running routed channel (CAN0).
    bus->openDevice(0);
    QTRY_VERIFY(bus->deviceOpen());
    bus->openChannel({0, 250, true});
    QTRY_VERIFY(bus->ready());
    start->click();
    QCOMPARE(start->text(), QStringLiteral("停止监听"));
    bus->stopChannels(1);
    QTRY_VERIFY(!bus->busy());
    QCOMPARE(errors.count(), 0);
    QCOMPARE(routeChanges.count(), 0);
    QCOMPARE(userStops.count(), 1);
    QCOMPARE(start->text(), QStringLiteral("开始监听"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("muted"));
    QVERIFY(labelText(page, "label_status").contains(QStringLiteral("通道已停止")));

    // 2. User closes device while monitoring.
    bus->openChannel({0, 250, true});
    QTRY_VERIFY(bus->ready());
    start->click();
    bus->close();
    QTRY_VERIFY(!bus->busy());
    QCOMPARE(errors.count(), 0);
    QCOMPARE(userStops.count(), 2);
    QCOMPARE(start->text(), QStringLiteral("开始监听"));
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("muted"));

    // 3. Dual channel running, user stops the routed channel (CAN0 -> route moves to CAN1).
    bus->openDevice(0);
    QTRY_VERIFY(bus->deviceOpen());
    bus->startAll({0, 250, true});
    QTRY_COMPARE(bus->runningMask(), 3);
    start->click();
    QCOMPARE(bus->selected(), 0);
    bus->stopChannels(1);
    QTRY_VERIFY(!bus->busy());
    QCOMPARE(bus->selected(), 1);
    QCOMPARE(errors.count(), 0);
    QCOMPARE(userStops.count(), 3);
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("muted"));

    // 4. Real hardware disconnect still reports a red danger error.
    start->click();
    fake->disconnected = true;
    QTRY_COMPARE(errors.count(), 1);
    QCOMPARE(labelTone(page, "label_status"), QStringLiteral("danger"));
    QTRY_VERIFY(!bus->busy());
    QVERIFY(!bus->ready());
}

void CanMonitorTest::canTimeoutAppliesImmediately()
{
    ControlledReceiver rx;
    rx.setCanTimeoutSec(10);
    QCOMPARE(rx.canTimeoutSec(), 10);
    QSignalSpy offline(&rx, &CanReceiver::signalCanOffline);

    CanProbePacket pkt{};
    pkt.probeIndex = 1;
    rx.now = 0;
    rx.updateFromPacket(pkt, QStringLiteral("192.0.2.1"));
    QCOMPARE(rx.scheduledTimerMs(), 10000);

    // Lowering the timeout updates the active timer immediately without restarting.
    rx.now = 500;
    rx.setCanTimeoutSec(1);
    QCOMPARE(rx.canTimeoutSec(), 1);
    QCOMPARE(rx.scheduledTimerMs(), 500);
    QCOMPARE(offline.count(), 0);

    rx.now = 1000;
    rx.setCanTimeoutSec(1);
    QCOMPARE(offline.count(), 1);
}

QTEST_MAIN(CanMonitorTest)
#include "monitor_test.moc"
