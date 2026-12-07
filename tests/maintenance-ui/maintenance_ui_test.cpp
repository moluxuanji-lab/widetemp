// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"

#include <QApplication>
#include <QDir>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTest>
#include <cmath>

namespace {
double luminance(const QColor &color)
{
    const auto linear = [](double n) { return n <= 0.04045 ? n / 12.92 : std::pow((n + 0.055) / 1.055, 2.4); };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}

double contrast(const QColor &first, const QColor &second)
{
    const double a = luminance(first), b = luminance(second);
    return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
}
}

class MaintenanceUiTest : public QObject
{
    Q_OBJECT
private slots:
    void layoutThemeAndFocus_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::addColumn<int>("width");
        QTest::newRow("light-wide") << false << 1050;
        QTest::newRow("dark-wide") << true << 1050;
        QTest::newRow("light-narrow") << false << 360;
        QTest::newRow("dark-narrow") << true << 360;
    }

    void layoutThemeAndFocus()
    {
        QFETCH(bool, dark);
        QFETCH(int, width);
        QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));
        QPalette palette = QApplication::palette();
        const QColor window(dark ? "#202020" : "#f3f3f3");
        const QColor base(dark ? "#2b2b2b" : "#ffffff");
        const QColor text(dark ? "#f1f1f1" : "#202020");
        palette.setColor(QPalette::Window, window);
        palette.setColor(QPalette::Base, base);
        palette.setColor(QPalette::WindowText, text);
        palette.setColor(QPalette::Text, text);
        palette.setColor(QPalette::Mid, QColor(dark ? "#515151" : "#c8c8c8"));
        palette.setColor(QPalette::Button, base);
        palette.setColor(QPalette::ButtonText, text);
        palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(dark ? "#89909a" : "#6b7280"));
        const QColor accent(dark ? "#76b9ed" : "#005fb8");
        const QColor accentText(dark ? "#12202c" : "#ffffff");
        const QColor badge(dark ? "#373737" : "#e9eef4");
        palette.setColor(QPalette::Highlight, accent);
        palette.setColor(QPalette::HighlightedText, accentText);
        palette.setColor(QPalette::AlternateBase, badge);
        QApplication::setPalette(palette);
        ModbusUptimeWidget page;

        page.resize(width, 720);
        page.show();
        QCoreApplication::processEvents();
        auto *scroll = page.findChild<QScrollArea *>("maintenanceOverviewScroll");
        auto *connection = page.findChild<QWidget *>("maintenanceConnectionCard");
        auto *versions = page.findChild<QWidget *>("maintenanceVersionsCard");
        auto *diagnostics = page.findChild<QWidget *>("maintenanceDiagnosticsCard");
        auto *state = page.findChild<QLabel *>("modbusUptimeState");
        auto *uptime = page.findChild<QLabel *>("modbusUptimeValue");
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        auto *disconnectButton = page.findChild<QPushButton *>("modbusUptimeDisconnect");
        auto *readButton = page.findChild<QPushButton *>("modbusDiagnosticsRefresh");
        QVERIFY(scroll && connection && versions && diagnostics && state && uptime);
        QVERIFY(connectButton && disconnectButton && readButton);
        QVERIFY(scroll->horizontalScrollBar()->maximum() == 0);
        QCOMPARE(uptime->text(), QStringLiteral("—"));
        QCOMPARE(state->text(), QStringLiteral("未连接"));
        QVERIFY(connectButton->isEnabled());
        QVERIFY(!disconnectButton->isEnabled());
        QVERIFY(!readButton->isEnabled());
        QVERIFY(contrast(state->palette().color(QPalette::WindowText),
                         connection->palette().color(QPalette::Base)) >= 4.5);

        const auto versionPos = versions->mapTo(scroll->widget(), QPoint{0, 0});
        const auto diagnosticPos = diagnostics->mapTo(scroll->widget(), QPoint{0, 0});
        if (width < 500) {
            QCOMPARE(versionPos.x(), diagnosticPos.x());
            QVERIFY(versionPos.y() < diagnosticPos.y());
        } else {
            QCOMPARE(versionPos.y(), diagnosticPos.y());
            QVERIFY(versionPos.x() < diagnosticPos.x());
        }

        connectButton->setFocus(Qt::TabFocusReason); // do not activate controls or open any connection
        QTRY_VERIFY(connectButton->hasFocus());
        QWidget *next = connectButton->nextInFocusChain();
        while (!qobject_cast<QPushButton *>(next) && next != connectButton)
            next = next->nextInFocusChain();
        QCOMPARE(next, disconnectButton);

        const auto capture = page.grab();
        const auto pixels = capture.toImage();
        const qreal dpr = capture.devicePixelRatio();
        const QPoint surface = connection->mapTo(&page, QPoint(connection->width() - 12, 25));
        QCOMPARE(pixels.pixelColor((QPointF(surface) * dpr).toPoint()), base);
        QCOMPARE(pixels.pixelColor((QPointF(3, 3) * dpr).toPoint()), window);
        const auto buttonSurface = connectButton->mapTo(&page, QPoint(10, connectButton->height() / 2));
        const auto badgeSurface = state->mapTo(&page, QPoint(3, state->height() / 2));
        QCOMPARE(pixels.pixelColor((QPointF(buttonSurface) * dpr).toPoint()), accent);
        QCOMPARE(pixels.pixelColor((QPointF(badgeSurface) * dpr).toPoint()), badge);
        QVERIFY(contrast(accent, accentText) >= 4.5);
        QVERIFY(contrast(badge, text) >= 4.5);
        const QString screenshots = qEnvironmentVariable("WIDETEMP_MAINTENANCE_SCREENSHOTS");
        if (!screenshots.isEmpty()) {
            const auto file = QString::fromLatin1(QTest::currentDataTag()) + QStringLiteral(".png");
            QVERIFY(capture.save(QDir(screenshots).filePath(file)));
        }

        // Stretch the displayed text only; this does not test any communication behavior.
        state->setText(QStringLiteral("界面长文字检查，").repeated(15));
        QCoreApplication::processEvents();
        QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        const auto target = connectButton->mapTo(scroll->viewport(), connectButton->rect().bottomRight());
        QVERIFY(target.x() < scroll->viewport()->width());
    }
};

QTEST_MAIN(MaintenanceUiTest)
#include "maintenance_ui_test.moc"
