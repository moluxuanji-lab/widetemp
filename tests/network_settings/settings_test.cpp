#include "configmanager.h"

#include <QSettings>
#include <QTemporaryDir>
#include "canreceiver.h"
#include <QtTest>

class NetworkSettingsTest : public QObject
{
    Q_OBJECT

private slots:
    void defaults();
    void canRotationAtMinimumTimeout();
    void persistenceAndInvalidInput();
    void badStoredData();
};

void NetworkSettingsTest::defaults()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    auto *cfg = ConfigManager::instance();
    cfg->loadSettings();

    QCOMPARE(cfg->defaultPort(), quint16(7000));
    QCOMPARE(cfg->timeoutSec(), 12);
    QCOMPARE(cfg->canTimeoutSec(), 3);
    QCOMPARE(cfg->allowedIPs(), (QStringList{"192.168.62.16", "192.168.62.17", "192.168.62.18",
                                           "192.168.62.66", "192.168.62.67", "192.168.62.68"}));
    QCOMPARE(cfg->mcuToBmsList().size(), 1);
    QCOMPARE(cfg->mcuToBmsList().first().address, QStringLiteral("192.168.60.100"));
    QCOMPARE(cfg->mcuToBmsList().first().port, quint16(17224));
    QCOMPARE(cfg->canSendTargets().size(), 1);
    QCOMPARE(cfg->canSendTargets().first().address, QStringLiteral("192.168.60.100"));
    QCOMPARE(cfg->canSendTargets().first().port, quint16(4001));
    QVERIFY(cfg->isLittleEndian());
    QCOMPARE(cfg->fireControl().multicastAddr, QStringLiteral("239.255.60.82"));
    QCOMPARE(cfg->fireControl().port, quint16(7300));
    QVERIFY(cfg->fireControl().littleEndian);
}

void NetworkSettingsTest::canRotationAtMinimumTimeout()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    LocalNetworkSettings settings;
    settings.canTimeoutSec = 1;
    QVERIFY(ConfigManager::saveNetworkSettings(settings).isEmpty());
    ConfigManager::instance()->loadSettings();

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
    for (int i = 24; i <= 32; ++i) {
        if (i != 25)
            send(i);
    }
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

void NetworkSettingsTest::persistenceAndInvalidInput()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    auto *cfg = ConfigManager::instance();
    cfg->loadSettings();

    LocalNetworkSettings changed;
    changed.udpPort = 19000;
    changed.canRxPort = 19001;
    changed.canTxPort = 19002;
    changed.timeoutSec = 27;
    changed.canTimeoutSec = 19;
    changed.canRxAddress = QStringLiteral("192.0.2.11");
    changed.canTxAddress = QStringLiteral("192.0.2.12");
    changed.allowedIPs = {QStringLiteral("192.0.2.8"), QStringLiteral(" 192.0.2.8 "),
                         QStringLiteral("192.0.2.9")};
    QVERIFY(ConfigManager::saveNetworkSettings(changed).isEmpty());
    QCOMPARE(cfg->defaultPort(), quint16(7000)); // no hot application
    cfg->loadSettings();

    QCOMPARE(cfg->defaultPort(), quint16(19000));
    QCOMPARE(cfg->timeoutSec(), 27);
    QCOMPARE(cfg->canTimeoutSec(), 19);
    QCOMPARE(cfg->mcuToBmsList().first().address, changed.canRxAddress);
    QCOMPARE(cfg->mcuToBmsList().first().port, quint16(19001));
    QCOMPARE(cfg->canSendTargets().first().address, changed.canTxAddress);
    QCOMPARE(cfg->canSendTargets().first().port, quint16(19002));
    QCOMPARE(cfg->allowedIPs(), (QStringList{"192.0.2.8", "192.0.2.9"}));
    QCOMPARE(cfg->fireControl().port, quint16(7300));

    auto invalid = changed;
    invalid.udpPort = invalid.canRxPort;
    QVERIFY(!ConfigManager::saveNetworkSettings(invalid).isEmpty());
    invalid = changed;
    invalid.allowedIPs.clear();
    QVERIFY(!ConfigManager::saveNetworkSettings(invalid).isEmpty());
    invalid = changed;
    invalid.canTxAddress = QStringLiteral("not-an-address");
    QVERIFY(!ConfigManager::saveNetworkSettings(invalid).isEmpty());
    invalid = changed;
    invalid.canTimeoutSec = ConfigManager::maxTimeoutSec + 1;
    QVERIFY(!ConfigManager::saveNetworkSettings(invalid).isEmpty());
    QCOMPARE(ConfigManager::savedNetworkSettings().udpPort, 19000);
    QCOMPARE(ConfigManager::savedNetworkSettings().canTxAddress, changed.canTxAddress);
}

void NetworkSettingsTest::badStoredData()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QSettings store(QSettings::IniFormat, QSettings::UserScope, "widetemp", "czxmhxt");
    store.setValue(QStringLiteral("network/local"), QVariantMap{{QStringLiteral("udpPort"), 19000}});
    store.sync();
    QVERIFY(store.status() == QSettings::NoError);
    const auto result = ConfigManager::savedNetworkSettings();
    QCOMPARE(result.udpPort, 7000);
    QCOMPARE(result.allowedIPs.size(), 6);
}

QTEST_GUILESS_MAIN(NetworkSettingsTest)
#include "settings_test.moc"
