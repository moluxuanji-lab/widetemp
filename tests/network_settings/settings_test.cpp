#include "configmanager.h"

#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

class NetworkSettingsTest : public QObject
{
    Q_OBJECT

private slots:
    void defaults();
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
