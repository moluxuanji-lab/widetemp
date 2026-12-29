// SPDX-License-Identifier: GPL-3.0-or-later
#include "devicerestartbutton.h"
#include "devicefactoryrestorebutton.h"
#include "modbusuptimewidget.h"
#include "../network_settings/readonly_ini_fixture.h"
#include <QTemporaryDir>
#include <functional>
#include <memory>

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

QMessageBox *confirmation(DeviceFactoryRestoreButton &button)
{
    return button.findChild<QMessageBox *>(QStringLiteral("deviceFactoryRestoreConfirmation"));
}

void startFactoryServer(QTcpServer &server, int &writes,
                        std::function<void(QTcpSocket *, const QByteArray &)> onFactoryWrite)
{
    QObject::connect(&server, &QTcpServer::newConnection, &server,
                     [&server, &writes, onFactoryWrite] {
        auto *socket = server.nextPendingConnection();
        auto pending = std::make_shared<QByteArray>();
        QObject::connect(socket, &QTcpSocket::readyRead, socket,
                         [socket, pending, &writes, onFactoryWrite] {
            pending->append(socket->readAll());
            while (pending->size() >= 12) {
                const QByteArray frame = pending->left(12);
                pending->remove(0, 12);
                const auto operation = frame.mid(7, 5).toHex();
                if (operation == "0300420002")
                    socket->write(frame.left(2) + QByteArray::fromHex("000000070103040000002a"));
                else if (operation == "0300400004")
                    socket->write(frame.left(2) + QByteArray::fromHex("0000000b010308800080000000002a"));
                else if (operation == "0300040006")
                    socket->write(frame.left(2) + QByteArray::fromHex("00000003018302"));
                else if (operation == "030080002a") {
                    QByteArray payload(DetectorTelemetry::PayloadBytes, '\0');
                    payload[1] = 1;
                    payload[3] = 8;
                    socket->write(frame.left(2) + QByteArray::fromHex("00000057010354") + payload);
                } else if (operation == "0303100001") {
                    socket->write(frame.left(2) + QByteArray::fromHex("000000050103020001"));
                } else if (operation == "0303110001") {
                    socket->write(frame.left(2) + QByteArray::fromHex("000000050103020001"));
                } else if (operation == "0603110001") {
                    ++writes;
                    onFactoryWrite(socket, frame);
                }
            }
        });
    });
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

        auto *factory = page.findChild<DeviceFactoryRestoreButton *>();
        QVERIFY(factory);
        QCOMPARE(factory->text(), QStringLiteral("恢复出厂固件"));
        QVERIFY(!factory->isEnabled());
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

    void capabilityProbesRetryAfterTransportFailure()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int connections = 0;
        int restartProbes = 0;
        int factoryProbes = 0;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            ++connections;
            auto pending = std::make_shared<QByteArray>();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, pending] {
                pending->append(socket->readAll());
                while (pending->size() >= 12) {
                    const QByteArray frame = pending->left(12);
                    pending->remove(0, 12);
                    const auto operation = frame.mid(7, 5).toHex();
                    if (operation == "0300420002")
                        socket->write(frame.left(2) + QByteArray::fromHex("000000070103040000002a"));
                    else if (operation == "0300400004")
                        socket->write(frame.left(2) + QByteArray::fromHex("0000000b010308800080000000002a"));
                    else if (operation == "0300040006")
                        socket->write(frame.left(2) + QByteArray::fromHex("00000003018302"));
                    else if (operation == "030080002a") {
                        QByteArray payload(DetectorTelemetry::PayloadBytes, '\0');
                        payload[1] = 1;
                        payload[3] = 8;
                        socket->write(frame.left(2) + QByteArray::fromHex("00000057010354") + payload);
                    } else if (operation == "0303100001") {
                        ++restartProbes;
                        if (restartProbes == 1) {
                            socket->disconnectFromHost();
                            return;
                        }
                        socket->write(frame.left(2) + QByteArray::fromHex("000000050103020001"));
                    } else if (operation == "0303110001") {
                        ++factoryProbes;
                        if (factoryProbes == 1) {
                            socket->disconnectFromHost();
                            return;
                        }
                        socket->write(frame.left(2) + QByteArray::fromHex("000000050103020001"));
                    }
                }
            });
        });

        ModbusUptimeWidget page(nullptr, QHostAddress::LocalHost, server.serverPort());
        page.show();
        auto *restart = page.findChild<DeviceRestartButton *>();
        auto *factory = page.findChild<DeviceFactoryRestoreButton *>();
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        QVERIFY(restart && factory && connectButton);
        connectButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(restart->isEnabled() && factory->isEnabled(), 8000);
        QCOMPARE(connections, 3);
        QCOMPARE(restartProbes, 3);
        QCOMPARE(factoryProbes, 2);
    }

    void capabilityProbeRetriesAfterTimeout()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int restartProbes = 0;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            auto pending = std::make_shared<QByteArray>();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, pending] {
                pending->append(socket->readAll());
                while (pending->size() >= 12) {
                    const QByteArray frame = pending->left(12);
                    pending->remove(0, 12);
                    const auto operation = frame.mid(7, 5).toHex();
                    if (operation == "0300420002")
                        socket->write(frame.left(2) + QByteArray::fromHex("000000070103040000002a"));
                    else if (operation == "0300400004")
                        socket->write(frame.left(2) + QByteArray::fromHex("0000000b010308800080000000002a"));
                    else if (operation == "0300040006")
                        socket->write(frame.left(2) + QByteArray::fromHex("00000003018302"));
                    else if (operation == "030080002a") {
                        QByteArray payload(DetectorTelemetry::PayloadBytes, '\0');
                        payload[1] = 1;
                        payload[3] = 8;
                        socket->write(frame.left(2) + QByteArray::fromHex("00000057010354") + payload);
                    } else if (operation == "0303100001") {
                        ++restartProbes;
                        if (restartProbes > 1)
                            socket->write(frame.left(2) + QByteArray::fromHex("000000050103020001"));
                    } else if (operation == "0303110001") {
                        socket->write(frame.left(2) + QByteArray::fromHex("000000050103020001"));
                    }
                }
            });
        });

        ModbusUptimeWidget page(nullptr, QHostAddress::LocalHost, server.serverPort());
        page.show();
        auto *restart = page.findChild<DeviceRestartButton *>();
        auto *factory = page.findChild<DeviceFactoryRestoreButton *>();
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        QVERIFY(restart && factory && connectButton);
        connectButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(restart->isEnabled() && factory->isEnabled(), 8000);
        QCOMPARE(restartProbes, 2);
    }

    void restartRejectionReprobesCapability()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int restartProbes = 0;
        int writes = 0;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            auto pending = std::make_shared<QByteArray>();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, pending] {
                pending->append(socket->readAll());
                while (pending->size() >= 12) {
                    const QByteArray frame = pending->left(12);
                    pending->remove(0, 12);
                    const auto operation = frame.mid(7, 5).toHex();
                    if (operation == "0300420002")
                        socket->write(frame.left(2) + QByteArray::fromHex("000000070103040000002a"));
                    else if (operation == "0300400004")
                        socket->write(frame.left(2) + QByteArray::fromHex("0000000b010308800080000000002a"));
                    else if (operation == "0300040006")
                        socket->write(frame.left(2) + QByteArray::fromHex("00000003018302"));
                    else if (operation == "030080002a") {
                        QByteArray payload(DetectorTelemetry::PayloadBytes, '\0');
                        payload[1] = 1;
                        payload[3] = 8;
                        socket->write(frame.left(2) + QByteArray::fromHex("00000057010354") + payload);
                    } else if (operation == "0303100001") {
                        ++restartProbes;
                        socket->write(frame.left(2) + QByteArray::fromHex("000000050103020001"));
                    } else if (operation == "0303110001")
                        socket->write(frame.left(2) + QByteArray::fromHex("000000050103020001"));
                    else if (operation == "0603100001") {
                        ++writes;
                        QByteArray reply = frame.left(7) + QByteArray::fromHex("8606");
                        reply[4] = 0;
                        reply[5] = 3;
                        socket->write(reply);
                    }
                }
            });
        });

        ModbusUptimeWidget page(nullptr, QHostAddress::LocalHost, server.serverPort());
        page.show();
        auto *restart = page.findChild<DeviceRestartButton *>();
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        auto *state = page.findChild<QLabel *>("modbusUptimeState");
        QVERIFY(restart && connectButton && state);
        connectButton->click();
        QTRY_VERIFY(restart->isEnabled());
        restart->click();
        QPointer<QMessageBox> dialog = confirmation(*restart);
        QVERIFY(dialog);
        dialog->button(QMessageBox::Ok)->click();
        QTRY_COMPARE(writes, 1);
        QTRY_VERIFY(restart->isEnabled());
        QCOMPARE(state->text(), QStringLiteral("设备忙，重启未受理"));
        QCOMPARE(restartProbes, 2);
    }

    void isolatedLoopbackDispatchesOnlyAfterConfirmation()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QFETCH(int, availability);
        int writes = 0;
        int telemetryReads = 0;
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
                        ++telemetryReads;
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
                    } else if (frame.mid(7, 5) == QByteArray::fromHex("0303110001")) {
                        auto payload = availability < 0 ? QByteArray::fromHex("00000003018302")
                                                        : QByteArray::fromHex("000000050103020001");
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
        connectButton->click();
        QTRY_VERIFY(telemetryReads >= 1);
        QTRY_VERIFY_WITH_TIMEOUT(telemetryReads >= 3, 10000);
        QCOMPARE(probes, 1);
        if (!armed) {
            QTRY_VERIFY(telemetryReads >= 2);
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
        QTRY_COMPARE(state->text(), QStringLiteral("重启已受理，请重连"));
        QVERIFY(state->toolTip().contains(QStringLiteral("已接受")));
        QCOMPARE(writes, 1);
        QVERIFY(!button->isEnabled());
    }

    void restartUsesOnlySuccessfullySavedAndExplicitlyConnectedTarget()
    {
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
        QTcpServer a,b;
        QVERIFY(a.listen(QHostAddress::LocalHost));
        QVERIFY2(b.listen(QHostAddress(QStringLiteral("127.0.0.2")),a.serverPort()),qPrintable(b.errorString()));
        int connA=0,connB=0,writeA=0,writeB=0;
        bool holdStatus=false;
        QPointer<QTcpSocket> held;
        QByteArray heldReply;
        const auto serve=[&](QTcpServer &server,int &connections,int &writes,bool canHold) {
            QObject::connect(&server,&QTcpServer::newConnection,&server,[&,canHold]{
                auto *socket=server.nextPendingConnection();
                ++connections;
                auto pending=std::make_shared<QByteArray>();
                QObject::connect(socket,&QTcpSocket::readyRead,socket,[&,socket,pending,canHold]{
                    pending->append(socket->readAll());
                    while (pending->size()>=12) {
                        const auto request=pending->left(12);
                        pending->remove(0,12);
                        const auto operation=request.mid(7,5).toHex();
                        if (operation=="0603100001") {
                            ++writes;
                            socket->write(request);
                        } else if (operation=="0300400004") {
                            const auto reply=request.left(2)+QByteArray::fromHex("0000000b010308800080000000002a");
                            if (canHold&&holdStatus) {
                                held=socket;
                                heldReply=reply;
                                holdStatus=false;
                            } else socket->write(reply);
                        } else if (operation=="0300040006") {
                            socket->write(request.left(2)+QByteArray::fromHex("00000003018302"));
                        } else if (operation=="030080002a") {
                            QByteArray data(DetectorTelemetry::PayloadBytes,char());
                            data[1]=1;
                            data[3]=8;
                            socket->write(request.left(2)+QByteArray::fromHex("00000057010354")+data);
                        } else if (operation=="0303100001") {
                            socket->write(request.left(2)+QByteArray::fromHex("000000050103020001"));
                        } else if (operation=="0303110001") {
                            socket->write(request.left(2)+QByteArray::fromHex("000000050103020001"));
                        }
                    }
                });
            });
        };
        serve(a,connA,writeA,true);
        serve(b,connB,writeB,false);
        using WidetempMaintenance::saveAddress;
        QVERIFY(saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
#ifdef Q_OS_UNIX
        const auto ini=LocalPreferences::open().fileName();
        ReadOnlyIni ro(ini);
        QVERIFY(ro.lock());
        if (!ro.effective())
            QSKIP("Effective privileges bypass the isolated read-only fixture");
        QVERIFY(!saveAddress(QStringLiteral("127.0.0.2")).isEmpty());
#endif
        ModbusUptimeWidget page(nullptr,QHostAddress{},a.serverPort());
        page.show();
        auto *restart=page.findChild<DeviceRestartButton *>();
        auto *connectButton=page.findChild<QPushButton *>("modbusUptimeConnect");
        auto *disconnectButton=page.findChild<QPushButton *>("modbusUptimeDisconnect");
        auto *target=page.findChild<QLabel *>("modbusMaintenanceTarget");
        QVERIFY(restart&&connectButton&&disconnectButton&&target);
        connectButton->click();
        QTRY_VERIFY(restart->isEnabled());
        QCOMPARE(connA,1);
        QCOMPARE(connB,0);
#ifdef Q_OS_UNIX
        ro.restore();
#endif
        restart->click();
        QPointer<QMessageBox> dialog=confirmation(*restart);
        QVERIFY(dialog&&!dialog->text().contains(QStringLiteral("127.0.0.1")));
        QVERIFY(saveAddress(QStringLiteral("127.0.0.2")).isEmpty());
        page.refreshMaintenanceTarget();
        QTRY_VERIFY(!dialog);
        QVERIFY(!restart->isEnabled());
        QCOMPARE(connB,0);
        QCOMPARE(writeA,0);
        QCOMPARE(writeB,0);

        // Queued restart must recheck even without the UI's refresh signal.
        QVERIFY(saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        page.refreshMaintenanceTarget();
        QTRY_VERIFY(restart->isEnabled());
        holdStatus=true;
        QTRY_VERIFY_WITH_TIMEOUT(held,4000);
        restart->click();
        dialog=confirmation(*restart);
        QVERIFY(dialog&&!dialog->text().contains(QStringLiteral("127.0.0.1")));
        dialog->button(QMessageBox::Ok)->click();
        QCOMPARE(writeA,0);
        QVERIFY(saveAddress(QStringLiteral("127.0.0.2")).isEmpty());
        held->write(heldReply);
        QTRY_VERIFY(target->text().contains(QStringLiteral("127.0.0.2")));
        QCOMPARE(writeA,0);
        QCOMPARE(writeB,0);
        disconnectButton->click();
        connectButton->click();
        QTRY_VERIFY(restart->isEnabled());
        QCOMPARE(connB,1);
        QCOMPARE(target->text(),QStringLiteral("127.0.0.2"));
        restart->click();
        dialog=confirmation(*restart);
        QVERIFY(dialog&&!dialog->text().contains(QStringLiteral("127.0.0.2")));
        QCOMPARE(writeB,0);
        dialog->button(QMessageBox::Ok)->click();
        QTRY_COMPARE(writeB,1);
        QCOMPARE(writeA,0);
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

    void factoryRestoreRequiresConfirmationAndCapability()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int writes = 0;
        bool capable = true;
        QByteArray pending;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, &server, [&, socket] {
                pending += socket->readAll();
                while (pending.size() >= 12) {
                    const QByteArray frame = pending.left(12);
                    pending.remove(0, 12);
                    const auto operation = frame.mid(7, 5).toHex();
                    if (operation == "0300420002")
                        socket->write(frame.left(2) + QByteArray::fromHex("000000070103040000002a"));
                    else if (operation == "0300400004")
                        socket->write(frame.left(2) + QByteArray::fromHex("0000000b010308800080000000002a"));
                    else if (operation == "0300040006")
                        socket->write(frame.left(2) + QByteArray::fromHex("00000003018302"));
                    else if (operation == "030080002a") {
                        QByteArray payload(DetectorTelemetry::PayloadBytes, '\0');
                        payload[1] = 1;
                        payload[3] = 8;
                        socket->write(frame.left(2) + QByteArray::fromHex("00000057010354") + payload);
                    } else if (operation == "0303100001")
                        socket->write(frame.left(2) + QByteArray::fromHex("000000050103020001"));
                    else if (operation == "0303110001") {
                        socket->write(frame.left(2) +
                            (capable ? QByteArray::fromHex("000000050103020001")
                                     : QByteArray::fromHex("00000003018302")));
                    } else if (operation == "0603110001") {
                        ++writes;
                        socket->write(frame);
                    }
                }
            });
        });
        ModbusUptimeWidget page(nullptr, QHostAddress::LocalHost, server.serverPort());
        page.show();
        auto *factory = page.findChild<DeviceFactoryRestoreButton *>();
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        auto *state = page.findChild<QLabel *>("modbusUptimeState");
        QVERIFY(factory && connectButton && state);
        QVERIFY(!factory->isEnabled());
        connectButton->click();
        QTRY_VERIFY(factory->isEnabled());

        factory->click();
        QPointer<QMessageBox> dialog = confirmation(*factory);
        QVERIFY(dialog && dialog->isVisible());
        QVERIFY(!dialog->text().contains(QStringLiteral("127.0.0.1")));
        QCOMPARE(dialog->defaultButton(), qobject_cast<QPushButton *>(dialog->button(QMessageBox::Cancel)));
        dialog->button(QMessageBox::Cancel)->click();
        QTRY_VERIFY(!dialog);
        QCOMPARE(writes, 0);
        QVERIFY(factory->isEnabled());

        factory->click();
        dialog = confirmation(*factory);
        QVERIFY(dialog && dialog->isVisible());
        dialog->button(QMessageBox::Ok)->click();
        QTRY_COMPARE(writes, 1);
        QTRY_COMPARE(state->text(), QStringLiteral("恢复已受理，请重连"));
        QVERIFY(state->toolTip().contains(QStringLiteral("恢复出厂固件")));
        QCOMPARE(writes, 1);
        QVERIFY(!factory->isEnabled());
    }

    void factoryDialogTracksTargetAndPendingRequest()
    {
        DeviceFactoryRestoreButton button;
        QSignalSpy requests(&button, &DeviceFactoryRestoreButton::factoryRestoreRequested);
        button.setTargetAddress("127.0.0.1");
        button.setFactoryRestoreAvailable(true);
        button.show();
        button.click();
        QPointer<QMessageBox> dialog = confirmation(button);
        QVERIFY(dialog);
        button.click();
        QCOMPARE(confirmation(button), dialog.data());
        button.setTargetAddress("127.0.0.2");
        QTRY_VERIFY(!dialog);
        button.click();
        dialog = confirmation(button);
        QVERIFY(dialog && !dialog->text().contains("127.0.0.2"));
        dialog->close();
        QTRY_VERIFY(!dialog);
        QCOMPARE(requests.size(), 0);
        button.click();
        dialog = confirmation(button);
        QVERIFY(dialog);
        dialog->button(QMessageBox::Ok)->click();
        button.click();
        QCOMPARE(requests.size(), 1);
        QVERIFY(!button.isEnabled());
    }

    void pendingDestructiveOperationBlocksTheOther_data()
    {
        QTest::addColumn<int>("firstOperation");
        QTest::newRow("restart") << 0;
        QTest::newRow("factory-restore") << 1;
    }

    void pendingDestructiveOperationBlocksTheOther()
    {
        QFETCH(int, firstOperation);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int restartWrites = 0;
        int factoryWrites = 0;
        QByteArray pending;
        QByteArray heldReply;
        QTcpSocket *peer = nullptr;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            peer = server.nextPendingConnection();
            QObject::connect(peer, &QTcpSocket::readyRead, &server, [&, peer] {
                pending += peer->readAll();
                while (pending.size() >= 12) {
                    const QByteArray frame = pending.left(12);
                    pending.remove(0, 12);
                    const auto operation = frame.mid(7, 5).toHex();
                    if (operation == "0300420002")
                        peer->write(frame.left(2) + QByteArray::fromHex("000000070103040000002a"));
                    else if (operation == "0300400004")
                        peer->write(frame.left(2) + QByteArray::fromHex("0000000b010308800080000000002a"));
                    else if (operation == "0300040006")
                        peer->write(frame.left(2) + QByteArray::fromHex("00000003018302"));
                    else if (operation == "030080002a") {
                        QByteArray payload(DetectorTelemetry::PayloadBytes, '\0');
                        payload[1] = 1;
                        payload[3] = 8;
                        peer->write(frame.left(2) + QByteArray::fromHex("00000057010354") + payload);
                    } else if (operation == "0303100001" || operation == "0303110001")
                        peer->write(frame.left(2) + QByteArray::fromHex("000000050103020001"));
                    else if (operation == "0603100001") {
                        ++restartWrites;
                        if (firstOperation == 0)
                            heldReply = frame;
                        else
                            peer->write(frame);
                    } else if (operation == "0603110001") {
                        ++factoryWrites;
                        if (firstOperation == 1)
                            heldReply = frame;
                        else
                            peer->write(frame);
                    }
                }
            });
        });
        ModbusUptimeWidget page(nullptr, QHostAddress::LocalHost, server.serverPort());
        page.show();
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        auto *restart = page.findChild<DeviceRestartButton *>();
        auto *factory = page.findChild<DeviceFactoryRestoreButton *>();
        auto *state = page.findChild<QLabel *>("modbusUptimeState");
        QVERIFY(connectButton && restart && factory && state);
        connectButton->click();
        QTRY_VERIFY(restart->isEnabled());
        QTRY_VERIFY(factory->isEnabled());

        if (firstOperation == 0) {
            restart->click();
            auto *dialog = confirmation(*restart);
            QVERIFY(dialog);
            dialog->button(QMessageBox::Ok)->click();
            QTRY_COMPARE(restartWrites, 1);
            QVERIFY(!factory->isEnabled());
            factory->click();
            QVERIFY(confirmation(*factory) == nullptr);
            QCOMPARE(factoryWrites, 0);
        } else {
            factory->click();
            auto *dialog = confirmation(*factory);
            QVERIFY(dialog);
            dialog->button(QMessageBox::Ok)->click();
            QTRY_COMPARE(factoryWrites, 1);
            QVERIFY(!restart->isEnabled());
            restart->click();
            QVERIFY(confirmation(*restart) == nullptr);
            QCOMPARE(restartWrites, 0);
        }

        QVERIFY(peer != nullptr);
        QVERIFY(!heldReply.isEmpty());
        peer->write(heldReply);
        QTRY_COMPARE(state->text(), firstOperation == 0
            ? QStringLiteral("重启已受理，请重连")
            : QStringLiteral("恢复已受理，请重连"));
        QVERIFY(state->toolTip().contains(firstOperation == 0
            ? QStringLiteral("设备已接受重启请求")
            : QStringLiteral("设备已接受恢复出厂固件请求")));
    }

    void factoryRestoreReconnect()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int writes = 0;
        startFactoryServer(server, writes, [](QTcpSocket *, const QByteArray &) {});
        ModbusUptimeWidget page(nullptr, QHostAddress::LocalHost, server.serverPort());
        page.show();
        auto *factory = page.findChild<DeviceFactoryRestoreButton *>();
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        QVERIFY(factory && connectButton);
        connectButton->click();
        QTRY_VERIFY(factory->isEnabled());
        factory->click();
        auto *dialog = confirmation(*factory);
        QVERIFY(dialog);
        QTest::keyClick(dialog, Qt::Key_Escape);
        QTRY_VERIFY(!confirmation(*factory));
        QTRY_VERIFY(factory->isEnabled());
        auto *socket = server.findChild<QTcpSocket *>();
        QVERIFY(socket);
        socket->disconnectFromHost();
        QTRY_VERIFY(!factory->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(factory->isEnabled(), 10000);
        QCOMPARE(writes, 0);
    }

    void factoryRestoreButtonDisabledWhenBoardLacksCapability_data()
    {
        QTest::addColumn<QByteArray>("reply");
        QTest::newRow("exception") << QByteArray::fromHex("00000003018302");
        QTest::newRow("zero") << QByteArray::fromHex("000000050103020000");
        QTest::newRow("reserved") << QByteArray::fromHex("000000050103020002");
    }

    void factoryRestoreButtonDisabledWhenBoardLacksCapability()
    {
        QFETCH(QByteArray, reply);
        bool polledAfterResponse = false;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray pending;
        bool answeredFactory = false;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, &server, [&, socket] {
                pending += socket->readAll();
                while (pending.size() >= 12) {
                    const QByteArray frame = pending.left(12);
                    pending.remove(0, 12);
                    if (answeredFactory)
                        polledAfterResponse = true;
                    const auto operation = frame.mid(7, 5).toHex();
                    if (operation == "0300420002")
                        socket->write(frame.left(2) + QByteArray::fromHex("000000070103040000002a"));
                    else if (operation == "0300400004")
                        socket->write(frame.left(2) + QByteArray::fromHex("0000000b010308800080000000002a"));
                    else if (operation == "0300040006")
                        socket->write(frame.left(2) + QByteArray::fromHex("00000003018302"));
                    else if (operation == "030080002a") {
                        QByteArray payload(DetectorTelemetry::PayloadBytes, '\0');
                        payload[1] = 1;
                        payload[3] = 8;
                        socket->write(frame.left(2) + QByteArray::fromHex("00000057010354") + payload);
                    } else if (operation == "0303100001")
                        socket->write(frame.left(2) + QByteArray::fromHex("000000050103020001"));
                    else if (operation == "0303110001") {
                        answeredFactory = true;
                        socket->write(frame.left(2) + reply);
                    }
                }
            });
        });
        ModbusUptimeWidget page(nullptr, QHostAddress::LocalHost, server.serverPort());
        page.show();
        auto *factory = page.findChild<DeviceFactoryRestoreButton *>();
        auto *restart = page.findChild<DeviceRestartButton *>();
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        QVERIFY(factory && restart && connectButton);
        connectButton->click();
        QTRY_VERIFY(polledAfterResponse);
        QTRY_VERIFY(restart->isEnabled());
        QVERIFY(!factory->isEnabled());
        factory->click();
        QVERIFY(confirmation(*factory) == nullptr);
    }

    void factoryRestoreRejectionRestoresIdleState()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int writes = 0;
        startFactoryServer(server, writes, [&writes](QTcpSocket *socket, const QByteArray &frame) {
            if (writes == 3)
                socket->write(frame);
            else
                socket->write(frame.left(2) + QByteArray::fromHex(
                    writes == 1 ? "00000003018604" : "00000003018606"));
        });
        ModbusUptimeWidget page(nullptr, QHostAddress::LocalHost, server.serverPort());
        page.show();
        auto *factory = page.findChild<DeviceFactoryRestoreButton *>();
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        auto *state = page.findChild<QLabel *>("modbusUptimeState");
        QVERIFY(factory && connectButton && state);
        connectButton->click();
        QTRY_VERIFY(factory->isEnabled());
        factory->click();
        auto *dialog = confirmation(*factory);
        QVERIFY(dialog && !dialog->text().contains(QStringLiteral("127.0.0.1")));
        dialog->button(QMessageBox::Ok)->click();
        QTRY_COMPARE(writes, 1);
        QTRY_COMPARE(state->text(), QStringLiteral("恢复被拒绝（4）"));
        QVERIFY(!connectButton->isEnabled()); /* rejection keeps the active session */
        QTRY_VERIFY(factory->isEnabled());
        QCOMPARE(writes, 1);
        factory->click();
        dialog = confirmation(*factory);
        QVERIFY(dialog);
        dialog->button(QMessageBox::Ok)->click();
        QTRY_COMPARE(state->text(), QStringLiteral("设备忙，恢复未受理"));
        QTRY_VERIFY(factory->isEnabled());
        QCOMPARE(writes, 2);
        factory->click();
        dialog = confirmation(*factory);
        QVERIFY(dialog);
        dialog->button(QMessageBox::Ok)->click();
        QTRY_COMPARE(state->text(), QStringLiteral("恢复已受理，请重连"));
        QVERIFY(state->toolTip().contains(QStringLiteral("设备已接受恢复出厂固件请求")));
        QCOMPARE(writes, 3);
    }

    void factoryRestoreDisconnectReportsUncertainResult()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int writes = 0;
        startFactoryServer(server, writes, [](QTcpSocket *socket, const QByteArray &) {
            socket->disconnectFromHost();
        });
        ModbusUptimeWidget page(nullptr, QHostAddress::LocalHost, server.serverPort());
        page.show();
        auto *factory = page.findChild<DeviceFactoryRestoreButton *>();
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        auto *state = page.findChild<QLabel *>("modbusUptimeState");
        QVERIFY(factory && connectButton && state);
        connectButton->click();
        QTRY_VERIFY(factory->isEnabled());
        factory->click();
        auto *dialog = confirmation(*factory);
        QVERIFY(dialog);
        dialog->button(QMessageBox::Ok)->click();
        QTRY_COMPARE(writes, 1);
        QTRY_COMPARE(state->text(), QStringLiteral("恢复未确认，请重连"));
        QVERIFY(state->toolTip().contains(QStringLiteral("恢复出厂固件结果未确认")));
        QVERIFY(connectButton->isEnabled());
        QVERIFY(!factory->isEnabled());
    }

    void factoryRestoreTimeoutReportsUncertainResult()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int writes = 0;
        startFactoryServer(server, writes, [](QTcpSocket *, const QByteArray &) {});
        ModbusUptimeWidget page(nullptr, QHostAddress::LocalHost, server.serverPort());
        page.show();
        auto *factory = page.findChild<DeviceFactoryRestoreButton *>();
        auto *connectButton = page.findChild<QPushButton *>("modbusUptimeConnect");
        auto *state = page.findChild<QLabel *>("modbusUptimeState");
        QVERIFY(factory && connectButton && state);
        connectButton->click();
        QTRY_VERIFY(factory->isEnabled());
        factory->click();
        auto *dialog = confirmation(*factory);
        QVERIFY(dialog);
        dialog->button(QMessageBox::Ok)->click();
        QTRY_COMPARE(writes, 1);
        QTRY_COMPARE_WITH_TIMEOUT(state->text(), QStringLiteral("恢复未确认，请重连"), 6000);
        QVERIFY(state->toolTip().contains(QStringLiteral("未收到恢复出厂固件应答")));
        QVERIFY(connectButton->isEnabled());
        QVERIFY(!factory->isEnabled());
    }
};

QTEST_MAIN(DeviceRestartButtonTest)
#include "widget_test.moc"
