// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"

extern "C" {
#include "modbus_uptime_protocol.h"
}

#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTcpServer>
#include <QTemporaryDir>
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

QByteArray detectorReply(const QByteArray &request, const ModbusDetectorSnapshot &snapshot)
{
    uint8_t bytes[MODBUS_DETECTOR_REPLY_CAPACITY];
    const auto count = modbus_readonly_reply(reinterpret_cast<const uint8_t *>(request.constData()),
                                            request.size(), 0, &snapshot, bytes, sizeof(bytes));
    return QByteArray(reinterpret_cast<const char *>(bytes), static_cast<int>(count));
}

void setRegister(QByteArray &payload, int reg, quint16 value)
{
    payload[2 * reg] = static_cast<char>(value >> 8);
    payload[2 * reg + 1] = static_cast<char>(value);
}
}

class ModbusUptimeWidgetTest : public QObject
{
    Q_OBJECT
    QTemporaryDir m_settings;
private slots:
    void initTestCase()
    {
        QVERIFY(m_settings.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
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
        QCOMPARE(request.mid(2).toHex(), QByteArray("0000000601030080002a"));
        peer->write(reply(request, 0)); // Old firmware explicitly rejects the new range.
        auto *detectorState = widget.findChild<QLabel *>("modbusDetectorState");
        QTRY_COMPARE(detectorState->text(), QStringLiteral("当前固件未提供探测器数据"));

        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        request = peer->readAll();
        QCOMPARE(request.mid(2).toHex(), QByteArray("00000006010300420002"));
        peer->write(reply(request, 65539));
        QTRY_COMPARE(value->text(), QStringLiteral("65539"));
        peer->disconnectFromHost();
        QTRY_COMPARE(value->text(), Unavailable);
        QVERIFY(state->text().contains(QStringLiteral("数据失效")));
        QVERIFY(start->isEnabled());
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

    void readsActualFlagsAndSamplesOnOneSession()
    {
        using DetectorTelemetry::Field;
        using DetectorTelemetry::LinkState;
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        widget.resize(820, 680);
        widget.show(); // CTest sets QT_QPA_PLATFORM=offscreen.
        auto *display = widget.findChild<QSpinBox *>("modbusDetectorDisplayCount");
        auto *detector = widget.findChild<QComboBox *>("modbusTrendDetector");
        auto *field = widget.findChild<QComboBox *>("modbusTrendField");
        auto *start = widget.findChild<QPushButton *>("modbusUptimeConnect");
        auto text = [&](const char *name) { return widget.findChild<QLabel *>(name)->text(); };
        QSignalSpy snapshots(&widget, &ModbusUptimeWidget::detectorSnapshotReceived);
        QSignalSpy interruptions(&widget, &ModbusUptimeWidget::detectorStreamInterrupted);

        display->setValue(4);
        start->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto uptime = peer->readAll();
        QCOMPARE(uptime.mid(2).toHex(), QByteArray("00000006010300420002"));
        peer->write(reply(uptime, 1234));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto request = peer->readAll();
        QCOMPARE(request.mid(2).toHex(), QByteArray("0000000601030080002a"));
        QVERIFY(!server.hasPendingConnections());

        ModbusDetectorSnapshot fixture{};
        fixture.count = MODBUS_DETECTOR_MAX;
        fixture.detectors[0] = { MODBUS_DETECTOR_ONLINE | MODBUS_DETECTOR_CURRENT, { -15, 0, 200, 0 } };
        fixture.detectors[1].flags = MODBUS_DETECTOR_ONLINE;
        fixture.detectors[2].flags = MODBUS_DETECTOR_MASKED;
        fixture.detectors[3] = { MODBUS_DETECTOR_ONLINE | MODBUS_DETECTOR_CURRENT, { -40, 516, 2047, 0x05 } };
        const auto response = detectorReply(request, fixture);
        QCOMPARE(response.size(), qsizetype(MODBUS_DETECTOR_REPLY_CAPACITY));
        const auto before = QDateTime::currentDateTimeUtc();
        peer->write(response.left(25));
        peer->flush();
        QTest::qWait(30);
        QCOMPARE(snapshots.size(), qsizetype(0));
        QCOMPARE(text("detector1Temperature"), Unavailable);
        peer->write(response.mid(25));
        QTRY_COMPARE(snapshots.size(), qsizetype(1));

        const auto snapshot = snapshots.at(0).at(0).value<DetectorTelemetry::Snapshot>();
        QCOMPARE(snapshot.detectorCount, 8);
        QVERIFY(snapshot.receivedUtc >= before && snapshot.receivedUtc <= QDateTime::currentDateTimeUtc());
        QCOMPARE(snapshot.receivedUtc.timeSpec(), Qt::UTC);
        QCOMPARE(text("detector1Temperature"), QStringLiteral("-15"));
        QCOMPARE(text("detector1Smoke"), QStringLiteral("0"));
        QCOMPARE(text("detector1Co"), QStringLiteral("200"));
        QCOMPARE(text("detector1Fault"), QStringLiteral("0x00（无自报故障）"));
        QCOMPARE(text("detector2Link"), QStringLiteral("在线，暂无有效帧"));
        QCOMPARE(text("detector2Fault"), Unavailable);
        QCOMPARE(text("detector3Link"), QStringLiteral("板端已屏蔽"));
        QCOMPARE(text("detector4Temperature"), QStringLiteral("-40"));
        QCOMPARE(text("detector4Smoke"), QStringLiteral("516"));
        QVERIFY(text("detector4Co").contains(QStringLiteral("自报故障")));
        QCOMPARE(text("detector4Fault"), QStringLiteral("0x05"));
        QCOMPARE(text("detector5Link"), QStringLiteral("离线／未响应"));
        QVERIFY(snapshot.detectors[0].value(Field::Smoke) == 0);
        QVERIFY(snapshot.detectors[1].link == LinkState::Online);
        QVERIFY(!snapshot.detectors[1].value(Field::Temperature));
        QVERIFY(!snapshot.detectors[2].value(Field::Fault));
        QVERIFY(snapshot.detectors[3].value(Field::Fault) == 5);
        QVERIFY(!snapshot.detectors[3].value(Field::Co));

        display->setValue(2);
        QVERIFY(widget.findChild<QWidget *>("detectorCard4")->isHidden());
        detector->setCurrentIndex(3);
        field->setCurrentIndex(3);
        QCOMPARE(detector->currentData().toInt(), 3);
        QCOMPARE(field->currentData().toInt(), int(Field::Fault));
        ModbusUptimeWidget reopened;
        QCOMPARE(reopened.findChild<QSpinBox *>("modbusDetectorDisplayCount")->value(), 2);

        // A display setting changes only the PC, not requests or collected slots.
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto nextUptime = peer->readAll();
        QCOMPARE(nextUptime.mid(2).toHex(), QByteArray("00000006010300420002"));
        peer->write(reply(nextUptime, 1235));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto nextTelemetry = peer->readAll();
        QCOMPARE(nextTelemetry.mid(2).toHex(), QByteArray("0000000601030080002a"));
        fixture.detectors[0] = {};
        peer->write(detectorReply(nextTelemetry, fixture));
        QTRY_COMPARE(snapshots.size(), qsizetype(2));
        QCOMPARE(text("detector1Link"), QStringLiteral("离线／未响应"));
        QCOMPARE(text("detector1Temperature"), Unavailable);
        const auto next = snapshots.at(1).at(0).value<DetectorTelemetry::Snapshot>();
        QVERIFY(next.detectors[3].value(Field::Smoke) == 516);
        QCOMPARE(interruptions.size(), qsizetype(0));
        peer->disconnectFromHost();
        QTRY_COMPARE(interruptions.size(), qsizetype(1));
        QVERIFY(interruptions.at(0).at(0).toDateTime() >= next.receivedUtc);
        QCOMPARE(text("detector4Link"), QStringLiteral("未知"));
        QCOMPARE(text("detector4Fault"), Unavailable);
        QVERIFY(start->isEnabled());
    }

    void validatesDetectorPayload()
    {
        using namespace DetectorTelemetry;
        const auto now = QDateTime::currentDateTimeUtc();
        QByteArray payload(PayloadBytes, '\0');
        setRegister(payload, 0, MODBUS_DETECTOR_VERSION);
        setRegister(payload, 1, 1);
        setRegister(payload, 2, MODBUS_DETECTOR_ONLINE | MODBUS_DETECTOR_CURRENT);
        const auto snapshot = decode(payload, now);
        QVERIFY(snapshot);
        QVERIFY(snapshot->detectors[0].value(Field::Temperature) == 0);
        QVERIFY(snapshot->detectors[0].value(Field::Fault) == 0);
        QVERIFY(!snapshot->detectors[1].value(Field::Fault));
        QVERIFY(!decode(payload.left(PayloadBytes - 1), now));

        const auto rejects = [&](int reg, quint16 value) {
            auto invalid = payload;
            setRegister(invalid, reg, value);
            return !decode(invalid, now);
        };
        QVERIFY(rejects(0, MODBUS_DETECTOR_VERSION + 1));
        QVERIFY(rejects(1, MaxDetectors + 1));
        QVERIFY(rejects(2, MODBUS_DETECTOR_CURRENT));
        QVERIFY(rejects(2, MODBUS_DETECTOR_ONLINE | MODBUS_DETECTOR_MASKED));
        QVERIFY(rejects(3, 165));
        QVERIFY(rejects(4, 517));
        QVERIFY(rejects(5, 2048));
        QVERIFY(rejects(6, 0x20));
        QVERIFY(rejects(7, MODBUS_DETECTOR_ONLINE));
    }

    void buildsCurvesWithPerFieldGapsAndReceiveTime()
    {
        using namespace DetectorTelemetry;
        const auto t0 = QDateTime::currentDateTimeUtc();
        std::deque<TrendSample> timeline;
        auto add = [&](int ms, LinkState link, bool present, quint16 faults, int temp) {
            Snapshot sample;
            sample.receivedUtc = t0.addMSecs(ms);
            sample.detectorCount = 2;
            sample.detectors[0] = {link, present, static_cast<qint16>(temp), 2, 3, faults};
            timeline.push_back({sample.receivedUtc, sample});
        };
        add(0, LinkState::Online, true, 0, -12);
        add(1000, LinkState::Online, true, 0, 0);
        add(2000, LinkState::Online, true, 0x08, 14);
        add(3000, LinkState::Online, true, 0, 15);
        timeline.push_back({t0.addMSecs(3600), std::nullopt});
        add(4000, LinkState::Masked, false, 0, 99);
        add(5000, LinkState::Offline, false, 0, 99);
        add(6000, LinkState::Online, false, 0, 99);
        add(7000, LinkState::Online, true, 0, 20);
        add(11000, LinkState::Online, true, 0, 22); // Poll stalled.
        add(10000, LinkState::Online, true, 0, 23); // PC clock adjusted.

        const auto temp = splitTrend(timeline, 0, Field::Temperature);
        QCOMPARE(temp.size(), size_t(5));
        QCOMPARE(temp[0].size(), size_t(2));
        QCOMPARE(temp[0][0].receiveMs, t0.toMSecsSinceEpoch());
        QCOMPARE(temp[0][1].value, 0);
        QCOMPARE(temp[1][0].value, 15);
        QCOMPARE(temp[2][0].value, 20);
        QCOMPARE(temp[3][0].value, 22);
        QCOMPARE(temp[4][0].value, 23);
        const auto smoke = splitTrend(timeline, 0, Field::Smoke);
        QCOMPARE(smoke.size(), size_t(4));
        QCOMPARE(smoke[0].size(), size_t(4));
        QCOMPARE(smoke[0][2].value, 2);
        QVERIFY(splitTrend(timeline, 1, Field::Co).empty());
        QVERIFY(splitTrend(timeline, -1, Field::Co).empty());
    }
};

QTEST_MAIN(ModbusUptimeWidgetTest)
#include "widget_test.moc"
