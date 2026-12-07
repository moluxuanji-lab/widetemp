// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"

extern "C" {
#include "modbus_uptime_protocol.h"
#include "../../lince_FireExitingGuisherController/libraries/HAL_Drivers/widetemp_reset_origin.h"
}

#include <QLabel>
#include <QRegularExpression>
#include <QPushButton>
#include <QTcpServer>
#include <QTest>

namespace {
const auto Unavailable = QStringLiteral("—");

QByteArray reply(const QByteArray &request, quint32 seconds, modbus_uptime_counters *counters = nullptr, quint16 rawReset = 0x0c, quint16 origin = 0)
{
    uint8_t bytes[MODBUS_UPTIME_RESPONSE_CAPACITY];
    modbus_uptime_counters unused{};
    if (!counters)
        counters = &unused;
    const modbus_diagnostic_snapshot snapshot{
        MODBUS_CCU_SNAPSHOT_VALID | 1u, MODBUS_CCU_SNAPSHOT_VALID | 0x20u, seconds,
        modbus_boot_cause_from_origin(rawReset, origin), rawReset};
    const size_t count = modbus_diagnostic_reply(reinterpret_cast<const uint8_t *>(request.constData()),
                                                 request.size(), &snapshot, counters, bytes);
    modbus_uptime_response_sent(counters, bytes, count);
    return QByteArray(reinterpret_cast<const char *>(bytes), static_cast<int>(count));
}
}

// Single-socket fixtures must finish the automatic version request before manual diagnostics.
void rejectLegacyVersion(QTcpSocket *peer)
{
    QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
    const QByteArray rx = peer->readAll();
    QCOMPARE(rx.mid(2).toHex(), QByteArray("00000006010300040006"));
    peer->write(reply(rx, 0));
}

class ModbusUptimeWidgetTest : public QObject
{
    Q_OBJECT
private slots:
    void doesNotDisplayFixedEndpoint()
    {
        const auto address = QStringLiteral("192.0.2.37");
        constexpr quint16 port = 48271;
        ModbusUptimeWidget widget(nullptr, QHostAddress(address), port);
        for (const auto *label : widget.findChildren<QLabel *>()) {
            QVERIFY(!label->text().contains(address));
            QVERIFY(!label->text().contains(QString::number(port)));
        }
    }

    void readAndInvalidateOnDisconnect()
    {
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *value = widget.findChild<QLabel *>("modbusUptimeValue");
        auto *start = widget.findChild<QPushButton *>("modbusUptimeConnect");
        start->click();

        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        QByteArray request = peer->readAll();
        QCOMPARE(request.mid(2).toHex(), QByteArray("00000006010300400006"));

        // Use the actual firmware responder, but intentionally fragment TCP delivery.
        QByteArray first = reply(request, 65538);
        QCOMPARE(first.size(), 21);
        peer->write(first.left(5));
        peer->flush();
        QTest::qWait(20);
        QCOMPARE(value->text(), Unavailable);
        peer->write(first.mid(5));
        QTRY_COMPARE(value->text(), QStringLiteral("65538"));
        rejectLegacyVersion(peer);
        QCOMPARE(state->text(), QStringLiteral("在线，数据有效"));

        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        request = peer->readAll();
        peer->write(reply(request, 65539, nullptr, 0x14, WIDETEMP_RESET_FROM_HOST));
        QTRY_COMPARE(value->text(), QStringLiteral("65539"));
        auto *boot = widget.findChild<QLabel *>("modbusBootCause");
        QVERIFY(boot->text().contains(QStringLiteral("上位机触发重启")));
        QVERIFY(boot->text().contains(QStringLiteral("0x14")));
        peer->disconnectFromHost();
        QTRY_COMPARE(value->text(), Unavailable);
        QVERIFY(state->text().contains(QStringLiteral("数据失效")));
        QCOMPARE(boot->text(), Unavailable);
        QVERIFY(!start->isEnabled());
        QVERIFY(state->text().contains(QStringLiteral("1 秒后重连")));
        QTRY_VERIFY(server.hasPendingConnections());
        auto *recovered = server.nextPendingConnection();
        QTRY_COMPARE(recovered->bytesAvailable(), qint64(12));
        QCOMPARE(value->text(), Unavailable);
        recovered->write(reply(recovered->readAll(), 65540));
        QTRY_COMPARE(value->text(), QStringLiteral("65540"));
    }

    void displaysThreePartDesktopBuildVersion()
    {
        const auto version = QStringLiteral(WIDETEMP_DESKTOP_VERSION);
        const QRegularExpression threeParts(QStringLiteral(R"(^[0-9]+\.[0-9]+\.[0-9]+$)"));
        QVERIFY(threeParts.match(version).hasMatch());
        QCoreApplication::setApplicationVersion(version);
        ModbusUptimeWidget widget;
        const auto *label = widget.findChild<QLabel *>("modbusDesktopVersion");
        QVERIFY(label);
        QCOMPARE(label->text(), QCoreApplication::applicationVersion());
    }

    void displaysInstalledBootloaderVersion()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *bootLabel = widget.findChild<QLabel *>("modbusBootVersion");
        QVERIFY(bootLabel);
        widget.findChild<QPushButton *>("modbusUptimeConnect")->click();

        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 12));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const QByteArray request = peer->readAll();
        uint8_t bytes[MODBUS_VERSION_RESPONSE_CAPACITY] = {0};
        struct modbus_uptime_counters counters{};
        const struct modbus_boot_version boot = {12, 34, 56};
        QCOMPARE(modbus_versioned_reply(reinterpret_cast<const uint8_t *>(request.constData()),
                                       request.size(), 12, 101, &boot, &counters, bytes), sizeof(bytes));
        peer->write(reinterpret_cast<const char *>(bytes), sizeof(bytes));
        QTRY_COMPARE(bootLabel->text(), QStringLiteral("12.34.56"));
        peer->disconnectFromHost();
        QTRY_COMPARE(bootLabel->text(), QStringLiteral("未读取"));
    }

    void readTimeoutInvalidatesOldValue()
    {
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *value = widget.findChild<QLabel *>("modbusUptimeValue");
        widget.findChild<QPushButton *>("modbusUptimeConnect")->click();

        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 123));
        QTRY_COMPARE(value->text(), QStringLiteral("123"));
        rejectLegacyVersion(peer);
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        QTRY_VERIFY(state->text().contains(QStringLiteral("读取超时")));
        QCOMPARE(value->text(), Unavailable);
    }

    void firstFailureRequiresManualRetry()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const quint16 port = server.serverPort();
        server.close();
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, port);
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *start = widget.findChild<QPushButton *>("modbusUptimeConnect");
        start->click();
        QTRY_VERIFY(state->text().contains(QStringLiteral("手动重试")));
        QVERIFY(start->isEnabled());
        QVERIFY(server.listen(QHostAddress::LocalHost, port));
        QTest::qWait(1100);
        QVERIFY(!server.hasPendingConnections());
        start->click();
        QTRY_VERIFY(server.hasPendingConnections());
    }

    void acceptedConnectionWithoutFirstFrameRetries()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *value = widget.findChild<QLabel *>("modbusUptimeValue");
        auto *refresh = widget.findChild<QPushButton *>("modbusDiagnosticsRefresh");
        widget.findChild<QPushButton *>("modbusUptimeConnect")->click();

        QTRY_VERIFY(server.hasPendingConnections());
        auto *silentPeer = server.nextPendingConnection();
        QTRY_COMPARE(silentPeer->bytesAvailable(), qint64(12));
        QCOMPARE(silentPeer->readAll().mid(2).toHex(), QByteArray("00000006010300400006"));
        QCOMPARE(value->text(), Unavailable);
        QVERIFY(!refresh->isEnabled());
        QTRY_VERIFY(state->text().contains(QStringLiteral("读取超时")));
        QVERIFY(state->text().contains(QStringLiteral("1 秒后重连")));

        QTRY_VERIFY(server.hasPendingConnections());
        auto *recovered = server.nextPendingConnection();
        QTRY_COMPARE(recovered->bytesAvailable(), qint64(12));
        QCOMPARE(value->text(), Unavailable);
        recovered->write(reply(recovered->readAll(), 29));
        QTRY_COMPARE(value->text(), QStringLiteral("29"));
        rejectLegacyVersion(recovered);
        QTRY_VERIFY(refresh->isEnabled());
    }

    void manualDisconnectStopsBackoff()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const quint16 port = server.serverPort();
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, port);
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *value = widget.findChild<QLabel *>("modbusUptimeValue");
        auto *start = widget.findChild<QPushButton *>("modbusUptimeConnect");
        auto *stop = widget.findChild<QPushButton *>("modbusUptimeDisconnect");
        start->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 777));
        QTRY_COMPARE(value->text(), QStringLiteral("777"));
        server.close();
        peer->disconnectFromHost();
        QTRY_VERIFY(state->text().contains(QStringLiteral("1 秒后重连")));
        QTRY_VERIFY(state->text().contains(QStringLiteral("2 秒后重连")));
        QCOMPARE(value->text(), Unavailable);
        QVERIFY(stop->isEnabled());
        stop->click();
        QCOMPARE(state->text(), QStringLiteral("已断开"));
        QVERIFY(server.listen(QHostAddress::LocalHost, port));
        QTest::qWait(2150);
        QVERIFY(!server.hasPendingConnections());
        QVERIFY(start->isEnabled());
        QVERIFY(!stop->isEnabled());
    }

    void readsUptimeFromLegacyFirmware()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        widget.findChild<QPushButton *>("modbusUptimeConnect")->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const QByteArray board = peer->readAll();
        QCOMPARE(board.mid(2).toHex(), QByteArray("00000006010300400006"));
        QByteArray unsupported = board.left(7);
        unsupported[5] = 3;
        unsupported += QByteArray::fromHex("8302");
        peer->write(unsupported);
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto uptime = peer->readAll();
        QCOMPARE(uptime.mid(2).toHex(), QByteArray("00000006010300420002"));
        peer->write(reply(uptime, 77));
        QTRY_COMPARE(widget.findChild<QLabel *>("modbusUptimeValue")->text(), QStringLiteral("77"));
        QCOMPARE(widget.findChild<QLabel *>("modbusBootCause")->text(), QStringLiteral("旧版固件不支持"));
    }

    void rejectsMismatchedTransaction()
    {
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *value = widget.findChild<QLabel *>("modbusUptimeValue");
        widget.findChild<QPushButton *>("modbusUptimeConnect")->click();

        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        QByteArray wrong = reply(peer->readAll(), 123);
        wrong[1] = static_cast<char>(wrong.at(1) ^ 1);
        peer->write(wrong);
        QTRY_VERIFY(state->text().contains(QStringLiteral("响应不匹配")));
        QCOMPARE(value->text(), Unavailable);
    }

    void readsDiagnosticsAsOneSnapshot()
    {
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *uptime = widget.findChild<QLabel *>("modbusUptimeValue");
        auto *requests = widget.findChild<QLabel *>("modbusDiagnosticsRequests");
        auto *exceptions = widget.findChild<QLabel *>("modbusDiagnosticsExceptions");
        auto *diagnosticsState = widget.findChild<QLabel *>("modbusDiagnosticsState");
        auto *refresh = widget.findChild<QPushButton *>("modbusDiagnosticsRefresh");
        QVERIFY(state && uptime && requests && exceptions && diagnosticsState && refresh);
        QVERIFY(!refresh->isEnabled());
        widget.findChild<QPushButton *>("modbusUptimeConnect")->click();

        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        modbus_uptime_counters counters{0x12345676u, 0x01020304u};
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 123, &counters));
        QTRY_COMPARE(uptime->text(), QStringLiteral("123"));
        rejectLegacyVersion(peer);
        QTRY_VERIFY(refresh->isEnabled());
        QCOMPARE(requests->text(), Unavailable);
        QCOMPARE(exceptions->text(), Unavailable);

        refresh->click();
        QVERIFY(!refresh->isEnabled());
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const QByteArray request = peer->readAll();
        QCOMPARE(request.mid(2).toHex(), QByteArray("00000006010303000004"));
        const QByteArray snapshot = reply(request, 123, &counters);
        QCOMPARE(snapshot.size(), 17);

        // Even with the entire first UInt32 received, neither value is shown until the full ADU arrives.
        peer->write(snapshot.left(13));
        peer->flush();
        QTest::qWait(20);
        QCOMPARE(requests->text(), Unavailable);
        QCOMPARE(exceptions->text(), Unavailable);
        peer->write(snapshot.mid(13));
        QTRY_COMPARE(requests->text(), QString::number(0x12345678u));
        QCOMPARE(exceptions->text(), QString::number(0x01020304u));
        QVERIFY(diagnosticsState->text().contains(QStringLiteral("非实时")));
        QCOMPARE(uptime->text(), QStringLiteral("123"));
        QCOMPARE(state->text(), QStringLiteral("在线，数据有效"));

        peer->disconnectFromHost();
        QTRY_COMPARE(requests->text(), Unavailable);
        QCOMPARE(exceptions->text(), Unavailable);
        QVERIFY(!refresh->isEnabled());
    }

    void olderFirmwareCanStillPollUptime()
    {
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *uptime = widget.findChild<QLabel *>("modbusUptimeValue");
        auto *requests = widget.findChild<QLabel *>("modbusDiagnosticsRequests");
        auto *exceptions = widget.findChild<QLabel *>("modbusDiagnosticsExceptions");
        auto *diagnosticsState = widget.findChild<QLabel *>("modbusDiagnosticsState");
        auto *refresh = widget.findChild<QPushButton *>("modbusDiagnosticsRefresh");
        QVERIFY(state && uptime && requests && exceptions && diagnosticsState && refresh);
        widget.findChild<QPushButton *>("modbusUptimeConnect")->click();

        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 123));
        QTRY_COMPARE(uptime->text(), QStringLiteral("123"));
        rejectLegacyVersion(peer);
        QTRY_VERIFY(refresh->isEnabled());
        refresh->click();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const QByteArray request = peer->readAll();
        QCOMPARE(request.mid(2).toHex(), QByteArray("00000006010303000004"));
        QByteArray oldFirmwareResponse = request.left(7);
        oldFirmwareResponse[5] = 3;
        oldFirmwareResponse += QByteArray::fromHex("8302");
        peer->write(oldFirmwareResponse);
        QTRY_VERIFY(diagnosticsState->text().contains(QStringLiteral("设备不支持")));
        QCOMPARE(requests->text(), Unavailable);
        QCOMPARE(exceptions->text(), Unavailable);
        QCOMPARE(state->text(), QStringLiteral("在线，数据有效"));

        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const QByteArray nextUptime = peer->readAll();
        QCOMPARE(nextUptime.mid(2).toHex(), QByteArray("00000006010300400006"));
        peer->write(reply(nextUptime, 124));
        QTRY_COMPARE(uptime->text(), QStringLiteral("124"));
    }

    void diagnosticsTimeoutDoesNotReuseOldSnapshot()
    {
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *requests = widget.findChild<QLabel *>("modbusDiagnosticsRequests");
        auto *exceptions = widget.findChild<QLabel *>("modbusDiagnosticsExceptions");
        auto *refresh = widget.findChild<QPushButton *>("modbusDiagnosticsRefresh");
        QVERIFY(state && requests && exceptions && refresh);
        widget.findChild<QPushButton *>("modbusUptimeConnect")->click();

        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        modbus_uptime_counters counters{5, 1};
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 10, &counters));
        rejectLegacyVersion(peer);
        QTRY_VERIFY(refresh->isEnabled());

        refresh->click();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 10, &counters));
        QTRY_COMPARE(requests->text(), QStringLiteral("7"));
        QCOMPARE(exceptions->text(), QStringLiteral("1"));

        refresh->click();
        QCOMPARE(requests->text(), Unavailable);
        QCOMPARE(exceptions->text(), Unavailable);
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        QTRY_VERIFY(state->text().contains(QStringLiteral("诊断读取超时")));
        QVERIFY(!refresh->isEnabled());
    }
};

QTEST_MAIN(ModbusUptimeWidgetTest)
#include "widget_test.moc"
