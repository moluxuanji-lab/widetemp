#include "configmanager.h"
#include "localpreferences.h"
#include "maintenanceendpoint.h"
#include "detectorreadoutstyle.h"
#include "readonly_ini_fixture.h"

#include <QDirIterator>
#include <QProcess>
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
    void oneLocalFileSurvivesRestart();
    void failedSaveRetainsPersistedTarget();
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

void NetworkSettingsTest::oneLocalFileSurvivesRestart()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());

    // Existing installations still use the old file and on-disk keys.
    const QString expectedFile = QDir(dir.path()).filePath(QStringLiteral("widetemp/czxmhxt.ini"));
    {
        QSettings legacy(expectedFile, QSettings::IniFormat);
        legacy.setValue(QStringLiteral("appearance/dark"), false);
        legacy.sync();
        QCOMPARE(legacy.status(), QSettings::NoError);
    }
    QCOMPARE(LocalPreferences::themeChoice(), 0);

    LocalNetworkSettings input;
    input.udpPort = 19700;
    input.canRxPort = 19701;
    input.timeoutSec = 23;
    QVERIFY(ConfigManager::saveNetworkSettings(input).isEmpty());
    using namespace WidetempMaintenance;
    QCOMPARE(savedAddress().toString(),QString::fromLatin1(Address));
    QVERIFY(saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
    for (const auto &bad : {QStringLiteral("127.1"),QStringLiteral("300.2.3.4"),
                            QStringLiteral("224.0.0.1"),QStringLiteral("::1"),QStringLiteral("127.0.0.1:502")}) {
        QVERIFY(!saveAddress(bad).isEmpty());
        QCOMPARE(savedAddress().toString(),QStringLiteral("127.0.0.1"));
    }
    QVERIFY(saveAddress(QStringLiteral("127.0.0.2")).isEmpty());
    QVERIFY(LocalPreferences::saveThemeChoice(1));
    QCOMPARE(LocalPreferences::saveDetectorDisplayCount(6), 6);
    {
        namespace Style=DetectorReadoutStyle;
        Style::Units units{};
        units[Style::Temperature]={1,QString{}};
        units[Style::Smoke]={3,QString{}};
        units[Style::Co]={3,QStringLiteral("本地标记")};
        QVERIFY(Style::save(units).isEmpty());
        for (const auto &bad : {QStringLiteral("ppb"),QStringLiteral("<b>"),
                                QStringLiteral("a\nb"),QString(17,QLatin1Char('x'))}) {
            units[Style::Co].custom=bad;
            QVERIFY(!Style::save(units).isEmpty());
            QCOMPARE(Style::label(Style::Co,Style::saved()[Style::Co]),QStringLiteral("本地标记"));
        }
        QVERIFY(!Style::validateCustom(Style::Temperature,QStringLiteral("℉")).isEmpty());
        QVERIFY(!Style::validateCustom(Style::Smoke,QStringLiteral("µg/m³")).isEmpty());
        QCOMPARE(Style::formatNumber(36.8),QStringLiteral("36.8"));
        QCOMPARE(Style::formatNumber(12),QStringLiteral("12.0"));
        QCOMPARE(Style::formatNumber(8),QStringLiteral("8.0"));
    }
    {
        auto store = LocalPreferences::open();
        store.sync();
        QCOMPARE(store.status(), QSettings::NoError);
    }

    QDirIterator files(dir.path(), QDir::Files, QDirIterator::Subdirectories);
    QVERIFY(files.hasNext());
    QCOMPARE(QDir::cleanPath(files.next()), QDir::cleanPath(expectedFile));
    QVERIFY(!files.hasNext());

    QProcess reopened;
    reopened.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--read-local-preferences"), dir.path()});
    QVERIFY2(reopened.waitForFinished(), qPrintable(reopened.errorString()));
    QCOMPARE(reopened.exitStatus(), QProcess::NormalExit);
    QCOMPARE(reopened.exitCode(), 0);
}

void NetworkSettingsTest::failedSaveRetainsPersistedTarget()
{
#ifndef Q_OS_UNIX
    QSKIP("Read-only INI fixture uses POSIX directory permissions");
#else
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
    using namespace WidetempMaintenance;
    QVERIFY(saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
    QVERIFY(LocalPreferences::saveThemeChoice(1));
    QCOMPARE(LocalPreferences::saveDetectorDisplayCount(7),7);
    LocalNetworkSettings net;
    net.udpPort=19041;
    QVERIFY(ConfigManager::saveNetworkSettings(net).isEmpty());
    QVERIFY(LocalPreferences::saveValues({{QStringLiteral("test/path/child"),12}}));
    const auto fileName=LocalPreferences::open().fileName();
    QFile file(fileName);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto bytes=file.readAll();
    file.close();
    ReadOnlyIni ro(fileName);
    QVERIFY(ro.lock());
    if (!ro.effective())
        QSKIP("Effective privileges bypass the isolated read-only fixture");
    QVERIFY(!saveAddress(QStringLiteral("127.0.0.2")).isEmpty());
    QCOMPARE(savedAddress().toString(),QStringLiteral("127.0.0.1"));
    QVERIFY(!LocalPreferences::saveThemeChoice(0));
    QCOMPARE(LocalPreferences::themeChoice(),1);
    QCOMPARE(LocalPreferences::saveDetectorDisplayCount(1),7);
    net.udpPort=19042;
    QVERIFY(!ConfigManager::saveNetworkSettings(net).isEmpty());
    QCOMPARE(ConfigManager::savedNetworkSettings().udpPort,19041);
    QVERIFY(!LocalPreferences::saveValues({{QStringLiteral("test/path"),99}}));
    QVERIFY(!LocalPreferences::readValue(QStringLiteral("test/path")).isValid());
    QCOMPARE(LocalPreferences::readValue(QStringLiteral("test/path/child")).toInt(),12);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(),bytes);
    file.close();
    const auto reopen=[&](const QString &expected) {
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(),
                    {QStringLiteral("--read-target"),dir.path(),expected});
        QVERIFY(child.waitForFinished());
        QCOMPARE(child.exitStatus(),QProcess::NormalExit);
        QCOMPARE(child.exitCode(),0);
    };
    reopen(QStringLiteral("127.0.0.1"));
    ro.restore();
    QVERIFY(saveAddress(QStringLiteral("127.0.0.2")).isEmpty());
    QCOMPARE(savedAddress().toString(),QStringLiteral("127.0.0.2"));
    reopen(QStringLiteral("127.0.0.2"));
#endif
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const auto arguments = app.arguments();
    if (arguments.size()==4 && arguments.at(1)==QStringLiteral("--read-target")) {
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,arguments.at(2));
        return WidetempMaintenance::savedAddress().toString()==arguments.at(3) ? 0 : 1;
    }
    if (arguments.size() == 3 && arguments.at(1) == QStringLiteral("--read-local-preferences")) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, arguments.at(2));
        const auto network = ConfigManager::savedNetworkSettings();
        namespace Style=DetectorReadoutStyle;
        const auto units=Style::saved();
        return network.udpPort == 19700 && network.canRxPort == 19701 && network.timeoutSec == 23
               && LocalPreferences::themeChoice() == 1 && LocalPreferences::detectorDisplayCount() == 6
               && WidetempMaintenance::savedAddress().toString()==QStringLiteral("127.0.0.2")
               && Style::label(Style::Temperature,units[Style::Temperature])==QStringLiteral("°C")
               && Style::label(Style::Smoke,units[Style::Smoke])==QStringLiteral("%")
               && Style::label(Style::Co,units[Style::Co])==QStringLiteral("本地标记")
            ? 0 : 1;
    }
    NetworkSettingsTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "settings_test.moc"
