// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"

extern "C" {
#include "modbus_uptime_protocol.h"
#include "../../lince_FireExitingGuisherController/libraries/HAL_Drivers/widetemp_reset_origin.h"
}

#include <QLabel>
#include <QPushButton>
#include <QTcpServer>
#include <QTest>

namespace {
const auto Unavailable = QStringLiteral("—");

QByteArray reply(const QByteArray &request, quint32 seconds, bool legacy = false, bool ccuValid = true, quint16 rawReset = 0x0c, quint16 origin = 0)
{
    uint8_t bytes[MODBUS_UPTIME_RESPONSE_CAPACITY];
    const auto *adu = reinterpret_cast<const uint8_t *>(request.constData());
    const modbus_diagnostic_snapshot snapshot = {
        quint16(ccuValid ? MODBUS_CCU_SNAPSHOT_VALID | 1u : 0u),
        quint16(ccuValid ? MODBUS_CCU_SNAPSHOT_VALID | 0x20u : 0u), seconds, modbus_boot_cause_from_origin(rawReset, origin), rawReset
    };
    const size_t count = legacy ? modbus_uptime_reply(adu, request.size(), seconds, bytes)
                                : modbus_diagnostic_reply(adu, request.size(), &snapshot, bytes);
    return QByteArray(reinterpret_cast<const char *>(bytes), static_cast<int>(count));
}
}

class ModbusUptimeWidgetTest : public QObject
{
    Q_OBJECT
private slots:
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
        QCOMPARE(state->text(), QStringLiteral("在线，数据有效"));
        auto *status = widget.findChild<QLabel *>("modbusBoardStatus");
        auto *faults = widget.findChild<QLabel *>("modbusBoardFaults");
        auto *boot = widget.findChild<QLabel *>("modbusBootCause");
        QCOMPARE(status->text(), QStringLiteral("一级报警"));
        QCOMPARE(faults->text(), QStringLiteral("CCU 离线"));
        QVERIFY(boot->text().contains(QStringLiteral("未知")));
        QVERIFY(boot->text().contains(QStringLiteral("0x0c")));

        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        request = peer->readAll();
        peer->write(reply(request, 65539, false, true, 0x10));
        QTRY_COMPARE(value->text(), QStringLiteral("65539"));
        QVERIFY(boot->text().contains(QStringLiteral("软件复位")));
        QVERIFY(boot->text().contains(QStringLiteral("0x10")));

        // Use the firmware source classifier over the wire: cause 9 alone
        // is not inferred from a generic software reset.
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 65540, false, true, 0x14, WIDETEMP_RESET_FROM_HOST));
        QTRY_COMPARE(value->text(), QStringLiteral("65540"));
        QVERIFY(boot->text().contains(QStringLiteral("上位机触发重启")));
        QVERIFY(boot->text().contains(QStringLiteral("0x14")));
        peer->disconnectFromHost();
        QTRY_COMPARE(value->text(), Unavailable);
        QVERIFY(state->text().contains(QStringLiteral("数据失效")));
        QVERIFY(start->isEnabled());
        QCOMPARE(status->text(), Unavailable);
        QCOMPARE(faults->text(), Unavailable);
        QCOMPARE(boot->text(), Unavailable);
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
        peer->write(reply(peer->readAll(), 123, false, false));
        QTRY_COMPARE(value->text(), QStringLiteral("123"));
        auto *status = widget.findChild<QLabel *>("modbusBoardStatus");
        QCOMPARE(status->text(), QStringLiteral("未知（尚无快照）"));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        QTRY_VERIFY(state->text().contains(QStringLiteral("读取超时")));
        QCOMPARE(value->text(), Unavailable);
        QCOMPARE(status->text(), Unavailable);
    }

    void readsUptimeFromLegacyFirmware()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        widget.findChild<QPushButton *>("modbusUptimeConnect")->click();
        auto *value = widget.findChild<QLabel *>("modbusUptimeValue");
        auto *faults = widget.findChild<QLabel *>("modbusBoardFaults");
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const QByteArray probe = peer->readAll();
        QCOMPARE(probe.mid(2).toHex(), QByteArray("00000006010300400006"));
        peer->write(reply(probe, 123, true));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        QByteArray uptake = peer->readAll();
        QCOMPARE(uptake.mid(2).toHex(), QByteArray("00000006010300420002"));
        QVERIFY(probe.left(2) != uptake.left(2));
        peer->write(reply(uptake, 123, true));
        QTRY_COMPARE(value->text(), QStringLiteral("123"));
        QCOMPARE(faults->text(), QStringLiteral("旧版固件不支持"));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        uptake = peer->readAll();
        QCOMPARE(uptake.mid(2).toHex(), QByteArray("00000006010300420002"));
        peer->write(reply(uptake, 124, true));
        QTRY_COMPARE(value->text(), QStringLiteral("124"));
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
};

QTEST_MAIN(ModbusUptimeWidgetTest)
#include "widget_test.moc"
