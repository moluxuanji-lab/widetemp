// SPDX-License-Identifier: GPL-3.0-or-later
#include "devicerestartbutton.h"
#include "modbusuptimewidget.h"

#include <QLabel>
#include <QList>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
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

    void isolatedLoopbackDispatchesOnlyAfterConfirmation_data()
    {
        QTest::addColumn<int>("availability");
        QTest::newRow("legacy-address-not-implemented") << -1;
        QTest::newRow("valid-but-disabled") << 0;
        QTest::newRow("valid-and-enabled") << 1;
        QTest::newRow("unknown-value") << 2;
    }

    void isolatedLoopbackDispatchesOnlyAfterConfirmation()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QFETCH(int, availability);
        int writes = 0;
        int probes = 0;
        QByteArray pending;
        bool armed = availability == 1;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, &server, [&, socket] {
                pending += socket->readAll();
                while (pending.size() >= 12) {
                    const QByteArray frame = pending.left(12);
                    pending.remove(0, 12);
                    if (frame.mid(7, 5) == QByteArray::fromHex("0300420002"))
                        socket->write(frame.left(2) + QByteArray::fromHex("000000070103040000002a"));
                    else if (frame.mid(7, 5) == QByteArray::fromHex("0300400004"))
                        socket->write(frame.left(2) + QByteArray::fromHex("0000000b010308800080000000002a"));
                    else if (frame.mid(7, 5) == QByteArray::fromHex("0300040006"))
                        socket->write(frame.left(2) + QByteArray::fromHex("00000003018302"));
                    else if (frame.mid(7, 5) == QByteArray::fromHex("030080002a")) {
                        // Continue the real telemetry polling sequence on this same loopback socket.
                        QByteArray payload(DetectorTelemetry::PayloadBytes, '\0');
                        payload[1] = 1; // Version 1.
                        payload[3] = 8; // Eight offline slots.
                        socket->write(frame.left(2) + QByteArray::fromHex("00000057010354") + payload);
                    } else if (frame.mid(7, 5) == QByteArray::fromHex("0303100001")) {
                        ++probes;
                        auto payload = availability < 0 ? QByteArray::fromHex("00000003018302")
                                                        : QByteArray::fromHex("000000050103020000");
                        if (availability >= 0)
                            payload[8] = char(availability == 2 ? 2 : int(armed));
                        socket->write(frame.left(2) + payload);
                    } else if (frame.mid(7, 5) == QByteArray::fromHex("0603100001")) {
                        ++writes;
                        armed = false;
                        socket->write(frame);
                    }
                }
            });
        });

        ModbusUptimeWidget page(nullptr, QHostAddress::LocalHost, server.serverPort());
        page.show();
        auto *button = page.findChild<DeviceRestartButton *>();
        auto *connectButton = page.findChild<QPushButton *>(QStringLiteral("modbusUptimeConnect"));
        auto *state = page.findChild<QLabel *>(QStringLiteral("modbusUptimeState"));
        QVERIFY(button && connectButton && state);
        QSignalSpy snapshots(&page, &ModbusUptimeWidget::detectorSnapshotReceived);
        connectButton->click();
        QTRY_VERIFY(snapshots.size() >= 1);
        QTRY_VERIFY(probes >= 1);
        if (!armed) {
            QTRY_VERIFY(snapshots.size() >= 2);
            QVERIFY(!button->isEnabled());
            button->click();
            QCOMPARE(writes, 0);
            QVERIFY(confirmation(*button) == nullptr);
            return;
        }
        QTRY_VERIFY(button->isEnabled());
        button->click();
        auto *dialog = confirmation(*button);
        QVERIFY(dialog);
        dialog->button(QMessageBox::Cancel)->click();
        QCOMPARE(writes, 0);
        button->click();
        dialog = confirmation(*button);
        QVERIFY(dialog);
        dialog->button(QMessageBox::Ok)->click();
        QTRY_COMPARE(writes, 1);
        QTRY_VERIFY(state->text().contains(QStringLiteral("已接受")));
        QCOMPARE(writes, 1);
        QVERIFY(!button->isEnabled());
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
