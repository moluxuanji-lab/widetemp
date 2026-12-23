// SPDX-License-Identifier: GPL-3.0-or-later
#include "configmanager.h"
#include "detectorreadoutstyle.h"
#include "fluentui.h"
#include "localpreferences.h"
#include "mainwindow.h"
#include "networkmanager.h"

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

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

        // Saved-but-unavailable NIC remains selected and is saved back unchanged.
        QCOMPARE(canTxInterface->currentData().toString(), QStringLiteral("192.0.2.254"));
        QVERIFY(canTxInterface->currentText().contains(QStringLiteral("当前未检测到")));
        QVERIFY(canTxInterface->findText(QStringLiteral("自动（系统默认路由）")) >= 0);
        for (const auto &option : NetworkManager::availableIpv4Interfaces())
            QVERIFY2(canTxInterface->findData(option.address) >= 0, qPrintable(option.address));
        saveNetwork->click();
        QCOMPARE(ConfigManager::savedNetworkSettings().canTxBindAddress,
                 QStringLiteral("192.0.2.254"));
        QTRY_VERIFY(hasLabelText(window, QStringLiteral("已保存。重新打开上位机后生效")));

        // Switching to automatic mode clears the persisted bind address.
        canTxInterface->setCurrentIndex(0);
        saveNetwork->click();
        QVERIFY(ConfigManager::savedNetworkSettings().canTxBindAddress.isEmpty());
        QTRY_VERIFY(hasLabelText(window, QStringLiteral("已保存。重新打开上位机后生效")));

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
        QTRY_VERIFY(hasLabelText(window, QStringLiteral("已保存。读数标签已更新，数值不变")));
        const auto savedUnits = Readout::saved();
        QCOMPARE(savedUnits[Readout::Temperature].selection, int(Readout::presets(Readout::Temperature).size()));
        QCOMPARE(savedUnits[Readout::Temperature].custom, QStringLiteral("测试单位"));
        tempCombo->setCurrentIndex(0);
        QVERIFY(!tempCustom->isVisible());
    }
};

QTEST_MAIN(MainWindowSettingsTest)
#include "mainwindow_settings_test.moc"
