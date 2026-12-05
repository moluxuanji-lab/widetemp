// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"

extern "C" {
#include "modbus_uptime_protocol.h"
}

#include <QLabel>
#include <QPushButton>
#include <QTcpServer>
#include <QTest>

namespace {
const auto Unavailable = QStringLiteral("—");

QByteArray reply(const QByteArray &request, quint32 seconds)
{
    uint8_t bytes[MODBUS_UPTIME_RESPONSE_CAPACITY];
    const size_t count = modbus_uptime_reply(reinterpret_cast<const uint8_t *>(request.constData()),
                                            request.size(), seconds, bytes);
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
        QCOMPARE(request.mid(2).toHex(), QByteArray("00000006010300420002"));

        // Use the actual firmware responder, but intentionally fragment TCP delivery.
        QByteArray first = reply(request, 65538);
        QCOMPARE(first.size(), 13);
        peer->write(first.left(5));
        peer->flush();
        QTest::qWait(20);
        QCOMPARE(value->text(), Unavailable);
        peer->write(first.mid(5));
        QTRY_COMPARE(value->text(), QStringLiteral("65538"));
        QCOMPARE(state->text(), QStringLiteral("在线，数据有效"));

        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        request = peer->readAll();
        QCOMPARE(request.mid(2).toHex(), QByteArray("00000006010300040006"));
        // Legacy firmware rejects only the newly added range; polling must continue.
        const QByteArray unavailable = reply(request, 65539);
        QCOMPARE(unavailable.mid(7).toHex(), QByteArray("8302"));
        peer->write(unavailable);
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        request = peer->readAll();
        peer->write(reply(request, 65539));
        QTRY_COMPARE(value->text(), QStringLiteral("65539"));
        peer->disconnectFromHost();
        QTRY_COMPARE(value->text(), Unavailable);
        QVERIFY(state->text().contains(QStringLiteral("数据失效")));
        QVERIFY(start->isEnabled());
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
        const struct modbus_boot_version boot = {12, 34, 56};
        QCOMPARE(modbus_versioned_reply(reinterpret_cast<const uint8_t *>(request.constData()),
                                       request.size(), 12, 101, &boot, bytes), sizeof(bytes));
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
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        QTRY_VERIFY(state->text().contains(QStringLiteral("读取超时")));
        QCOMPARE(value->text(), Unavailable);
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
