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
        peer->write(reply(request, 65539));
        QTRY_COMPARE(value->text(), QStringLiteral("65539"));
        peer->disconnectFromHost();
        QTRY_COMPARE(value->text(), Unavailable);
        QVERIFY(state->text().contains(QStringLiteral("数据失效")));
        QVERIFY(!start->isEnabled());
        QVERIFY(state->text().contains(QStringLiteral("1 秒后重连")));
        QTRY_VERIFY(server.hasPendingConnections());
        auto *recovered = server.nextPendingConnection();
        QTRY_COMPARE(recovered->bytesAvailable(), qint64(12));
        QCOMPARE(value->text(), Unavailable);
        recovered->write(reply(recovered->readAll(), 65540));
        QTRY_COMPARE(value->text(), QStringLiteral("65540"));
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
