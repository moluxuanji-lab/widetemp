// SPDX-License-Identifier: GPL-3.0-or-later
#include "devicerestartbutton.h"
#include "modbusuptimewidget.h"

#include <QList>
#include <QMessageBox>
#include <QTest>

namespace {
class FakeRestartBackend : public QObject
{
public:
    explicit FakeRestartBackend(DeviceRestartButton &button)
    {
        connect(&button, &DeviceRestartButton::restartRequested, this, [this](quint64 id) {
            requests.append(id);
        });
    }

    QList<quint64> requests;
};

QMessageBox *confirmation(DeviceRestartButton &button)
{
    return button.findChild<QMessageBox *>(QStringLiteral("deviceRestartConfirmation"));
}
}

class DeviceRestartButtonTest : public QObject
{
    Q_OBJECT

private slots:
    void maintenancePageHasOneDisabledRestartButton()
    {
        ModbusUptimeWidget page;
        const auto entries = page.findChildren<DeviceRestartButton *>();
        QCOMPARE(entries.size(), 1);
        auto &button = *entries.first();
        FakeRestartBackend backend(button);
        QCOMPARE(button.text(), QStringLiteral("重启"));
        QVERIFY(!button.icon().isNull());
        QVERIFY(!button.isEnabled());
        button.click();
        QVERIFY(confirmation(button) == nullptr);
        QVERIFY(backend.requests.isEmpty());
    }

    void cancelEscapeAndCloseDoNotDispatch()
    {
        DeviceRestartButton button;
        FakeRestartBackend backend(button);
        button.setRestartAvailable(true);
        button.show();

        button.click();
        QPointer<QMessageBox> dialog = confirmation(button);
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(dialog->defaultButton(), qobject_cast<QPushButton *>(dialog->button(QMessageBox::Cancel)));
        QCOMPARE(dialog->escapeButton(), dialog->button(QMessageBox::Cancel));
        QVERIFY(backend.requests.isEmpty());
        dialog->button(QMessageBox::Cancel)->click();
        QTRY_VERIFY(!dialog);
        QVERIFY(button.isEnabled());
        QVERIFY(backend.requests.isEmpty());

        button.click();
        dialog = confirmation(button);
        QVERIFY(dialog && dialog->isVisible());
        QTest::keyClick(dialog, Qt::Key_Escape);
        QTRY_VERIFY(!dialog);
        QVERIFY(button.isEnabled());
        QVERIFY(backend.requests.isEmpty());

        button.click();
        dialog = confirmation(button);
        QVERIFY(dialog && dialog->isVisible());
        QVERIFY(dialog->close());
        QTRY_VERIFY(!dialog);
        QVERIFY(button.isEnabled());
        QVERIFY(backend.requests.isEmpty());
    }

    void confirmationDispatchesOnceAndPendingBlocksRepeats()
    {
        DeviceRestartButton button;
        FakeRestartBackend backend(button);
        button.setRestartAvailable(true);
        button.show();

        button.click();
        button.click(); // A second first-stage click must not open another dialog.
        QCOMPARE(button.findChildren<QMessageBox *>().size(), 1);
        QPointer<QMessageBox> dialog = confirmation(button);
        QVERIFY(dialog && dialog->isVisible());
        QVERIFY(backend.requests.isEmpty());
        dialog->button(QMessageBox::Ok)->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(backend.requests.size(), 1);
        const quint64 first = backend.requests.first();
        QVERIFY(first != 0);
        QVERIFY(!button.isEnabled());

        button.click();
        button.setRestartAvailable(false);
        button.setRestartAvailable(true);
        button.finishRestartRequest(first + 1);
        QVERIFY(!button.isEnabled());
        QCOMPARE(backend.requests.size(), 1);
        QVERIFY(confirmation(button) == nullptr);

        button.finishRestartRequest(first);
        QVERIFY(button.isEnabled());
        button.click();
        dialog = confirmation(button);
        QVERIFY(dialog && dialog->isVisible());
        dialog->button(QMessageBox::Ok)->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(backend.requests.size(), 2);
        const quint64 second = backend.requests.last();
        QVERIFY(second != 0 && second != first);
        button.finishRestartRequest(first); // A stale completion cannot unblock a new request.
        QVERIFY(!button.isEnabled());
        button.setRestartAvailable(false);
        button.finishRestartRequest(second);
        QVERIFY(!button.isEnabled());
    }

    void capabilityLossClosesUnconfirmedDialog()
    {
        DeviceRestartButton button;
        FakeRestartBackend backend(button);
        button.setRestartAvailable(true);
        button.show();
        button.click();
        QPointer<QMessageBox> dialog = confirmation(button);
        QVERIFY(dialog && dialog->isVisible());

        button.setRestartAvailable(false);
        QTRY_VERIFY(!dialog);
        QVERIFY(!button.isEnabled());
        button.click();
        QVERIFY(confirmation(button) == nullptr);
        QVERIFY(backend.requests.isEmpty());
    }
};

QTEST_MAIN(DeviceRestartButtonTest)
#include "widget_test.moc"
