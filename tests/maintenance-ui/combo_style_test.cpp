// SPDX-License-Identifier: GPL-3.0-or-later
#include "fluentui.h"

#include <QDir>
#include <QGuiApplication>
#include <QScreen>
#include <QSignalSpy>
#include <QStyleOptionComboBox>
#include <QTest>
#include <cmath>

namespace {
double comboLuminance(const QColor &c)
{
    const auto lin = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
}
double comboContrast(const QColor &a, const QColor &b)
{
    const double la = comboLuminance(a), lb = comboLuminance(b);
    return (qMax(la, lb) + 0.05) / (qMin(la, lb) + 0.05);
}
QColor pixel(const QPixmap &rendering, QPoint point)
{
    return rendering.toImage().pixelColor((QPointF(point) * rendering.devicePixelRatio()).toPoint());
}

bool nearColorIn(const QPixmap &rendering, const QRect &logicalRect, const QColor &color)
{
    const qreal scale = rendering.devicePixelRatio();
    const QImage image = rendering.toImage();
    const QRect physical((QPointF(logicalRect.topLeft()) * scale).toPoint(),
                         (QPointF(logicalRect.bottomRight()) * scale).toPoint());
    const QRect usable = physical.intersected(image.rect());
    for (int y = usable.top(); y <= usable.bottom(); ++y) {
        for (int x = usable.left(); x <= usable.right(); ++x) {
            const auto q = image.pixelColor(x, y);
            if (qAbs(q.red() - color.red()) <= 5 && qAbs(q.green() - color.green()) <= 5
                && qAbs(q.blue() - color.blue()) <= 5)
                return true;
        }
    }
    return false;
}

void screenshot(QWidget *widget, const QString &suffix)
{
    const auto output = qEnvironmentVariable("WIDETEMP_DROPDOWN_SCREENSHOTS");
    if (!output.isEmpty()) {
        const QString tag = QString::fromLatin1(QTest::currentDataTag());
        QVERIFY(widget->grab().save(QDir(output).filePath(tag + '-' + suffix + QStringLiteral(".png"))));
    }
}

class TestCombo : public QComboBox
{
public:
    using QComboBox::QComboBox;
    QRect arrowRect() const
    {
        QStyleOptionComboBox opt;
        initStyleOption(&opt);
        return style()->subControlRect(QStyle::CC_ComboBox, &opt, QStyle::SC_ComboBoxArrow, this);
    }
};
}

class ComboStyleTest : public QObject
{
    Q_OBJECT
private slots:
    void choices_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::addColumn<bool>("systemPaletteFixture");
        QTest::addColumn<int>("width");
        QTest::newRow("light") << false << false << 340;
        QTest::newRow("dark-narrow") << true << false << 172;
        QTest::newRow("contrast-palette-simulation") << true << true << 172;
    }

    void choices()
    {
        QFETCH(bool, dark);
        QFETCH(bool, systemPaletteFixture);
        QFETCH(int, width);

        qApp->setStyle(new FluentUI::WidgetStyle);
        FluentUI::applyTheme(dark);
        if (systemPaletteFixture) {
            // Inject a distinctive system-like palette; this isn't Windows OS high contrast.
            QPalette system;
            for (const auto role : {QPalette::Base, QPalette::AlternateBase, QPalette::Window})
                system.setColor(role, QColor("#171c29"));
            for (const auto role : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText,
                                    QPalette::PlaceholderText, QPalette::Mid})
                system.setColor(role, QColor("#fbf3c5"));
            system.setColor(QPalette::Highlight, QColor("#f4d74f"));
            system.setColor(QPalette::HighlightedText, QColor("#252032"));
            qApp->setPalette(system);
            FluentUI::setComboColors(system, system.color(QPalette::WindowText), true);
            qApp->setStyleSheet(FluentUI::comboStyleSheet());
        }
        const auto colors = FluentUI::comboColors;
        QWidget window;
        window.resize(410, 465);
        TestCombo combo(&window);
        combo.setGeometry(20, 36, width, 36);
        combo.addItem(QStringLiteral("mg/m³（默认）"), 42);
        combo.addItem(QStringLiteral("百分比 %"), 7);
        const QString longName = QStringLiteral("很长的自定义显示单位，完整名称保留 · μg/m³（原始数值不换算）");
        combo.addItem(longName, 17);
        combo.setCurrentIndex(0);
        QSignalSpy change(&combo, qOverload<int>(&QComboBox::currentIndexChanged));
        QSignalSpy activation(&combo, qOverload<int>(&QComboBox::activated));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        combo.setFocus(Qt::TabFocusReason);
        QCoreApplication::processEvents();
        QVERIFY(dynamic_cast<FluentUI::ComboPopupItems *>(combo.itemDelegate()));

        const QRect arrow = combo.arrowRect();
        QVERIFY(combo.rect().contains(arrow.center()));
        const auto closed = combo.grab();
        const QColor expectedRestArrow = systemPaletteFixture ? QColor(Qt::white)
                                         : (colors.ink.lightness() > 128 ? QColor(Qt::white) : QColor("#202020"));
        QVERIFY(nearColorIn(closed, arrow.adjusted(3, 4, -3, -4), expectedRestArrow));
        screenshot(&window, QStringLiteral("closed"));
        if (systemPaletteFixture) {
            QTest::mouseMove(&window, QPoint(4, 4));
            QTest::mouseMove(&combo, QPoint(20, 18)); // not over the arrow itself
            QCoreApplication::processEvents();
            const auto closedHover = combo.grab();
            QCOMPARE(pixel(closedHover, QPoint(width - 45, combo.height() / 2)), colors.hover);
            QVERIFY(nearColorIn(closedHover, arrow.adjusted(3, 4, -3, -4), QColor("#202020")));
            QVERIFY(!nearColorIn(closedHover, arrow.adjusted(3, 4, -3, -4), QColor(Qt::white)));
            screenshot(&window, QStringLiteral("closed-hover"));

            // P1 regression: disabled high-contrast QComboBox must NOT reuse Highlight behind WindowText.
            combo.setEnabled(false);
            QCoreApplication::processEvents();
            const auto disabledShot = combo.grab();
            const QColor disabledBg = pixel(disabledShot, QPoint(width - 45, combo.height() / 2));
            QVERIFY(disabledBg != colors.hover);
            QCOMPARE(disabledBg, colors.disabledBg);
            QVERIFY(comboContrast(colors.muted, disabledBg) >= 4.5);
            combo.setEnabled(true);
            QCoreApplication::processEvents();
        } else {
            // Normal themes keep the arrow neutral at rest and tint it accent on hover.
            QTest::mouseMove(&window, QPoint(4, 4));
            QTest::mouseMove(&combo, QPoint(20, 18));
            QCoreApplication::processEvents();
            const auto closedHover = combo.grab();
            QVERIFY(nearColorIn(closedHover, arrow.adjusted(3, 4, -3, -4), colors.accent));
        }

        QTest::mouseClick(&combo, Qt::LeftButton, {}, arrow.center());
        QAbstractItemView *view = combo.view();
        QTRY_VERIFY(view->isVisible());
        const auto row = [&](int i) { return view->visualRect(combo.model()->index(i, 0)).intersected(view->viewport()->rect()); };
        const auto stripe = [&](int i) {
            const auto r = row(i);
            return QRect(r.right() - 24, r.center().y() - 6, 17, 14);
        };
        QCOMPARE(combo.currentIndex(), 0);
        QCOMPARE(view->currentIndex().row(), 0);
        for (int i=0; i<combo.count(); ++i)
            QVERIFY2(!row(i).isEmpty(), qPrintable(QStringLiteral("row %1: (%2, %3, %4, %5), viewport %6 × %7")
                .arg(i).arg(row(i).x()).arg(row(i).y()).arg(row(i).width()).arg(row(i).height())
                .arg(view->viewport()->width()).arg(view->viewport()->height())));

        // The pointer moves to one row, while the committed choice stays on another.
        const QPoint hover = row(1).center();
        QTest::mouseMove(view->viewport(), row(0).center());
        QCoreApplication::processEvents();
        QTest::mouseMove(view->viewport(), hover);
        QTRY_COMPARE(view->currentIndex().row(), 1);
        const auto hovered = view->viewport()->grab();
        QCOMPARE(pixel(hovered, QPoint(row(1).right() - 31, row(1).center().y())), colors.hover);
        const QColor tick = systemPaletteFixture ? colors.hoverInk : colors.accent;
        QVERIFY(nearColorIn(hovered, stripe(0), tick));
        QVERIFY(!nearColorIn(hovered, stripe(1), tick));
        QVERIFY(nearColorIn(hovered, row(1).adjusted(8, 4, -34, -4), colors.hoverInk));
        screenshot(view->parentWidget(), QStringLiteral("hover"));
        QCOMPARE(combo.currentData().toInt(), 42);
        QCOMPARE(change.count(), 0);
        QCOMPARE(activation.count(), 0);

        QTest::keyClick(view, Qt::Key_Down);
        QTRY_COMPARE(view->currentIndex().row(), 2);
        QCOMPARE(combo.currentIndex(), 0);
        QCoreApplication::processEvents();
        const auto focused = view->viewport()->grab();
        QCOMPARE(pixel(focused, QPoint(row(2).right() - 12, row(2).center().y())), colors.hover);
        QVERIFY(nearColorIn(focused, stripe(0), tick));
        QVERIFY(!nearColorIn(focused, stripe(2), tick));
        screenshot(view->parentWidget(), QStringLiteral("focus-and-selected"));
        const QRect focusEdge(row(2).center().x() - 22, row(2).top() + 1, 44, 3);
        QVERIFY(nearColorIn(focused, focusEdge, systemPaletteFixture ? colors.hoverInk : colors.focus));
        QCOMPARE(combo.itemText(2), longName);
        QTest::keyClick(view, Qt::Key_Escape);
        QTRY_VERIFY(!view->isVisible());
        QCOMPARE(combo.currentData().toInt(), 42);
        QCOMPARE(change.count(), 0);
        QCOMPARE(activation.count(), 0);

        combo.setFocus(Qt::TabFocusReason);
        QTest::keyClick(&combo, Qt::Key_Space);
        QTRY_VERIFY(view->isVisible());
        QTest::keyClick(view, Qt::Key_End);
        QTRY_COMPARE(view->currentIndex().row(), 2);
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_VERIFY(!view->isVisible());
        QCOMPARE(combo.currentText(), longName);
        QCOMPARE(combo.currentData().toInt(), 17);
        QCOMPARE(change.count(), 1);
        QCOMPARE(activation.count(), 1);
        QCOMPARE(combo.width(), width);
        QVERIFY(combo.rect().contains(combo.arrowRect().center()));
        screenshot(&window, QStringLiteral("committed-long"));
        const QPoint point = combo.rect().center();
        QHelpEvent tip(QEvent::ToolTip, point, combo.mapToGlobal(point));
        QApplication::sendEvent(&combo, &tip);
        QVERIFY(QToolTip::text().contains(longName));
        QToolTip::hideText();
    }
};

QTEST_MAIN(ComboStyleTest)
#include "combo_style_test.moc"
