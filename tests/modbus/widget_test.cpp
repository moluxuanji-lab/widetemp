// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbusuptimewidget.h"
#include "deviceconfigdraftwidget.h"
#include <QMessageBox>

extern "C" {
#include "modbus_uptime_protocol.h"
#include "config_store.h"
}

#include <QElapsedTimer>
#include <QLabel>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QComboBox>
#include <QSettings>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QPushButton>
#include <QTcpServer>
#include <QTest>

namespace {
const auto Unavailable = QStringLiteral("—");

QByteArray reply(const QByteArray &request, quint32 seconds, modbus_uptime_counters *counters = nullptr)
{
    uint8_t bytes[MODBUS_UPTIME_RESPONSE_CAPACITY];
    modbus_uptime_counters unused{};
    if (!counters)
        counters = &unused;
    const modbus_diagnostic_snapshot snapshot{
        MODBUS_CCU_SNAPSHOT_VALID | 1u, MODBUS_CCU_SNAPSHOT_VALID | 0x22u, seconds};
    const size_t count = modbus_diagnostic_reply(reinterpret_cast<const uint8_t *>(request.constData()),
                                                 request.size(), &snapshot, counters, bytes);
    modbus_uptime_response_sent(counters, bytes, count);
    return QByteArray(reinterpret_cast<const char *>(bytes), static_cast<int>(count));
}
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

// Complete the automatic version request in single-socket fixtures.
void rejectLegacyVersion(QTcpSocket *peer)
{
    QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
    const QByteArray rx = peer->readAll();
    QCOMPARE(rx.mid(2).toHex(), QByteArray("00000006010300040006"));
    peer->write(reply(rx, 0));
}

static void replyConfigRead(QTcpSocket *peer)
{
    QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
    const auto request = peer->readAll();
    QCOMPARE(request.mid(4), QByteArray::fromHex("0006010301100009"));
    uint8_t response[CONFIG_STORE_REPLY_CAPACITY]{};
    auto read = [](ConfigStore *out) { *out = config_store_default; return CONFIG_STORE_OK; };
    const auto count = config_store_reply(reinterpret_cast<const uint8_t *>(request.constData()),
                                          request.size(), read, nullptr, response);
    QCOMPARE(count, size_t(CONFIG_STORE_REPLY_CAPACITY));
    QCOMPARE(peer->write(reinterpret_cast<const char *>(response), count), qint64(count));
}

static void confirmConfig(QPushButton *button)
{
    QTimer::singleShot(10,button,[] {
        if (auto *box=qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            if (auto *yes=box->button(QMessageBox::Yes)) yes->click();
    });
    button->click();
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

    void configurationSharesPollingSocket()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QSignalSpy connections(&server, &QTcpServer::newConnection);
        ModbusUptimeWidget live(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *start = live.findChild<QPushButton *>("modbusUptimeConnect");
        auto *stop = live.findChild<QPushButton *>("modbusUptimeDisconnect");
        auto *state = live.findChild<QLabel *>("modbusUptimeState");
        auto *read = live.findChild<QPushButton *>("configReadDevice");
        auto *write = live.findChild<QPushButton *>("configWriteDevice");
        auto *restore = live.findChild<QPushButton *>("configRestoreDevice");
        QVERIFY(start && stop && state && read && write && restore);
        QVERIFY(!live.findChild<QLabel *>("configMaintenanceNotice"));
        start->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(),777));
        rejectLegacyVersion(peer);
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto poll=peer->readAll();
        QCOMPARE(poll.mid(8,2).toHex(),QByteArray("0080"));
        read->click();
        QVERIFY(!read->isEnabled());
        QTest::qWait(40);
        QCOMPARE(peer->bytesAvailable(),qint64(0));
        peer->write(poll.left(4)+QByteArray::fromHex("0003018302"));
        replyConfigRead(peer);
        QTRY_VERIFY(write->isEnabled() && restore->isEnabled());
        for (auto *button:{write,restore}) {
            confirmConfig(button);
            QTRY_COMPARE(peer->bytesAvailable(),qint64(CONFIG_STORE_FC16_WRITE_SIZE));
            const auto sent=peer->readAll();
            QCOMPARE(sent.at(7),char(16));
            peer->write(sent.left(4)+QByteArray::fromHex("0006")+sent.mid(6,6));
            QTRY_COMPARE(peer->bytesAvailable(),qint64(12));
            QVERIFY(sent.left(2)!=peer->peek(2));
            if (button==write) QTest::qWait(1100); // no polling between FC16 and readback
            replyConfigRead(peer);
            QTRY_VERIFY(write->isEnabled());
        }
        QTRY_COMPARE(peer->bytesAvailable(),qint64(12));
        const auto resumed=peer->readAll();
        QCOMPARE(resumed.mid(8,2).toHex(),QByteArray("0040"));
        QCOMPARE(connections.size(),1);
        QVERIFY(!start->isEnabled() && stop->isEnabled());
        stop->click();
        read->click();
        QVERIFY(!read->isEnabled() && !write->isEnabled() && !restore->isEnabled());
        QVERIFY(live.findChild<QPushButton *>("configLoadDraft")->isEnabled());
        QVERIFY(live.findChild<QPushButton *>("configSaveDraft")->isEnabled());
        QTest::qWait(100);
        QCOMPARE(connections.size(),1);
        start->click();
        QTRY_VERIFY(server.hasPendingConnections());
        peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        QVERIFY(!read->isEnabled());
        peer->write(reply(peer->readAll(),778));
        rejectLegacyVersion(peer);
        QVERIFY(read->isEnabled() && !write->isEnabled() && !restore->isEnabled());
        read->click();
        replyConfigRead(peer);
        QTRY_VERIFY(write->isEnabled() && restore->isEnabled());
        QCOMPARE(connections.size(),2);
    }

    void sharedReadExceptionAndTimeout()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ModbusUptimeWidget live(nullptr,QHostAddress::LocalHost,server.serverPort());
        auto *read=live.findChild<QPushButton *>("configReadDevice");
        auto *snapshot=live.findChild<QLabel *>("configDeviceSnapshot");
        auto *state=live.findChild<QLabel *>("modbusUptimeState");
        live.findChild<QPushButton *>("modbusUptimeConnect")->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer=server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(),qint64(12));
        peer->write(reply(peer->readAll(),123));
        rejectLegacyVersion(peer);
        read->click();
        QTRY_COMPARE(peer->bytesAvailable(),qint64(12));
        const auto request=peer->readAll();
        QCOMPARE(request.mid(8,2).toHex(),QByteArray("0110"));
        QVERIFY(state->text().contains(QStringLiteral("暂停")));
        peer->write(request.left(4)+QByteArray::fromHex("0003018306"));
        QTRY_VERIFY(read->isEnabled());
        QVERIFY(snapshot->text().contains(QStringLiteral("设备忙")));
        QVERIFY(!state->text().contains(QStringLiteral("暂停")));
        QTRY_COMPARE(peer->bytesAvailable(),qint64(12));
        const auto poll=peer->readAll();
        QCOMPARE(poll.mid(8,2).toHex(),QByteArray("0080"));
        read->click();
        peer->write(poll.left(4)+QByteArray::fromHex("0003018302"));
        QTRY_COMPARE(peer->bytesAvailable(),qint64(12));
        QCOMPARE(peer->readAll().mid(8,2).toHex(),QByteArray("0110"));
        QTRY_VERIFY_WITH_TIMEOUT(snapshot->text().contains(QStringLiteral("读取失败")),4500);
        QVERIFY(!read->isEnabled());
        QTRY_VERIFY(server.hasPendingConnections());
        auto *retry=server.nextPendingConnection();
        QTRY_COMPARE(retry->bytesAvailable(),qint64(12));
        QCOMPARE(retry->readAll().mid(8,2).toHex(),QByteArray("0040"));
        live.findChild<QPushButton *>("modbusUptimeDisconnect")->click();
        read->click();
        QVERIFY(!read->isEnabled());
        QVERIFY(!server.hasPendingConnections());
    }

    void interruptedSharedWriteIsNeverRetried()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ModbusUptimeWidget live(nullptr,QHostAddress::LocalHost,server.serverPort());
        auto *read=live.findChild<QPushButton *>("configReadDevice");
        auto *write=live.findChild<QPushButton *>("configWriteDevice");
        auto *snapshot=live.findChild<QLabel *>("configDeviceSnapshot");
        live.findChild<QPushButton *>("modbusUptimeConnect")->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer=server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(),qint64(12));
        peer->write(reply(peer->readAll(),777));
        rejectLegacyVersion(peer);
        read->click();
        replyConfigRead(peer);
        QTRY_VERIFY(write->isEnabled());
        confirmConfig(write);
        QTRY_COMPARE(peer->bytesAvailable(),qint64(CONFIG_STORE_FC16_WRITE_SIZE));
        peer->readAll();
        peer->disconnectFromHost();
        QTRY_VERIFY(snapshot->text().contains(QStringLiteral("写入结果未知")));
        QVERIFY(!write->isEnabled() && !read->isEnabled());
        QTRY_VERIFY(server.hasPendingConnections());
        auto *retry=server.nextPendingConnection();
        QTRY_COMPARE(retry->bytesAvailable(),qint64(12));
        QCOMPARE(retry->readAll().at(7),char(3));
    }

    void configurationKeepsEndpointUntilReadbackEnds()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QSignalSpy connections(&server, &QTcpServer::newConnection);
        ModbusUptimeWidget live(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *start = live.findChild<QPushButton *>("modbusUptimeConnect");
        auto *state = live.findChild<QLabel *>("modbusUptimeState");
        auto *read = live.findChild<QPushButton *>("configReadDevice");
        auto *write = live.findChild<QPushButton *>("configWriteDevice");
        auto *snapshot = live.findChild<QLabel *>("configDeviceSnapshot");
        QVERIFY(start && state && read && write && snapshot);
        start->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(),777));
        rejectLegacyVersion(peer);
        read->click();
        replyConfigRead(peer);
        QTRY_VERIFY(write->isEnabled());
        confirmConfig(write);
        QTRY_COMPARE(peer->bytesAvailable(), qint64(CONFIG_STORE_FC16_WRITE_SIZE));
        const auto sent = peer->readAll();
        QCOMPARE(sent.at(7), char(16));
        QVERIFY(!start->isEnabled());
        peer->write(sent.left(4) + QByteArray::fromHex("0006") + sent.mid(6, 6));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        QCOMPARE(peer->readAll().mid(4), QByteArray::fromHex("0006010301100009"));
        live.findChild<QPushButton *>("modbusUptimeDisconnect")->click();
        QVERIFY(!read->isEnabled() && !write->isEnabled());
        QVERIFY(snapshot->text().contains(QStringLiteral("写入结果未知")));
        QCOMPARE(connections.size(), 1);
    }

    void dynamicMaintenanceTargetSharesOnlyItsOwnSession()
    {
        QTcpServer a, b;
        QVERIFY(a.listen(QHostAddress::LocalHost));
        QVERIFY(b.listen(QHostAddress(QStringLiteral("127.0.0.2")), a.serverPort()));
        QSettings settings(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("widetemp"),
                           QStringLiteral("czxmhxt"));
        const auto key = QStringLiteral("network/maintenanceTargetIp");
        const auto old = settings.value(key);
        const auto reset = qScopeGuard([&] {
            if (old.isValid()) settings.setValue(key, old);
            else settings.remove(key);
            settings.sync();
        });
        settings.setValue(key, QStringLiteral("127.0.0.1"));
        settings.sync();
        ModbusUptimeWidget live(nullptr, {}, a.serverPort());
        auto *start = live.findChild<QPushButton *>("modbusUptimeConnect");
        auto *stop = live.findChild<QPushButton *>("modbusUptimeDisconnect");
        auto *read = live.findChild<QPushButton *>("configReadDevice");
        auto *write = live.findChild<QPushButton *>("configWriteDevice");
        auto *notice = live.findChild<QLabel *>("configDeviceSnapshot");
        QVERIFY(start && stop && read && write && notice);
        start->click();
        read->click();
        QVERIFY(!read->isEnabled());
        QTRY_VERIFY(a.hasPendingConnections());
        auto *peer = a.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 777));
        rejectLegacyVersion(peer);

        read->click();
        replyConfigRead(peer);
        QTRY_VERIFY(write->isEnabled());
        settings.setValue(key, QStringLiteral("127.0.0.2"));
        settings.sync();
        live.refreshMaintenanceTarget();
        QVERIFY(!read->isEnabled() && !write->isEnabled());
        read->click();
        QTest::qWait(100);
        QVERIFY(!b.hasPendingConnections());
        stop->click();
        start->click();
        QTRY_VERIFY(b.hasPendingConnections());
        peer = b.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 888));
        rejectLegacyVersion(peer);
        QVERIFY(read->isEnabled() && !write->isEnabled());
        read->click();
        replyConfigRead(peer);
        QTRY_VERIFY(write->isEnabled());
    }

    void differentEndpointsDoNotBlock_data()
    {
        QTest::addColumn<bool>("samePort");
        QTest::newRow("same IP, different port") << false;
        QTest::newRow("different IP, same port") << true;
    }

    void differentEndpointsDoNotBlock()
    {
        QFETCH(bool, samePort);
        QTcpServer a, b;
        QVERIFY(a.listen(QHostAddress::LocalHost));
        const auto target = samePort ? QHostAddress(QStringLiteral("127.0.0.2"))
                                     : QHostAddress(QHostAddress::LocalHost);
        QVERIFY2(b.listen(target, samePort ? a.serverPort() : 0), qPrintable(b.errorString()));
        ModbusUptimeWidget live(nullptr, QHostAddress::LocalHost, a.serverPort());
        ModbusUptimeWidget second(nullptr, target, b.serverPort());
        live.findChild<QPushButton *>("modbusUptimeConnect")->click();
        second.findChild<QPushButton *>("modbusUptimeConnect")->click();
        QTRY_VERIFY(a.hasPendingConnections() && b.hasPendingConnections());
        auto *peer = b.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 777));
        rejectLegacyVersion(peer);
        second.findChild<QPushButton *>("configReadDevice")->click();
        replyConfigRead(peer);
        QTRY_VERIFY(second.findChild<QPushButton *>("configWriteDevice")->isEnabled());
        QVERIFY(!live.findChild<QPushButton *>("configReadDevice")->isEnabled());
    }

    void detectorCountSettingsAreLocalAndPersistent()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        constexpr int NarrowViewportWidth = 360;
        // Simulate a host area narrower than the Windows monitoring page.
        widget.resize(NarrowViewportWidth, 650);
        widget.show();
        QVERIFY(!widget.findChild<QPushButton *>("modbusDetectorSettings"));
        auto *connect = widget.findChild<QPushButton *>("modbusUptimeConnect");
        auto *disconnect = widget.findChild<QPushButton *>("modbusUptimeDisconnect");
        auto *restart = widget.findChild<QPushButton *>("deviceRestartButton");
        QVERIFY(connect && disconnect && restart);
        QCOMPARE(connect->size(), disconnect->size());
        QCOMPARE(connect->size(), restart->size());
        QVERIFY(!restart->isEnabled());
        auto visibleCards = [](QWidget &page) {
            int visible = 0;
            for (int i = 1; i <= DetectorTelemetry::MaxDetectors; ++i) {
                auto *card = page.findChild<QWidget *>(QStringLiteral("detectorCard%1").arg(i));
                if (card && !card->isHidden())
                    ++visible;
            }
            return visible;
        };
        widget.setDisplayCount(3);
        QCOMPARE(visibleCards(widget), 3);
        widget.setDisplayCount(4);
        QCOMPARE(visibleCards(widget), 4);
        widget.setDisplayCount(10);
        QCOMPARE(visibleCards(widget), 8);
        QVERIFY(!server.hasPendingConnections());

        ModbusUptimeWidget reopened;
        QCOMPARE(visibleCards(reopened), 8);
        QCOMPARE(reopened.displayCount(), 10);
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
        auto *detector = widget.findChild<QComboBox *>("modbusTrendDetector");
        auto *field = widget.findChild<QComboBox *>("modbusTrendField");
        auto *start = widget.findChild<QPushButton *>("modbusUptimeConnect");
        auto text = [&](const char *name) { return widget.findChild<QLabel *>(name)->text(); };
        QSignalSpy snapshots(&widget, &ModbusUptimeWidget::detectorSnapshotReceived);
        QSignalSpy interruptions(&widget, &ModbusUptimeWidget::detectorStreamInterrupted);

        widget.setDisplayCount(4);
        start->click();
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto uptime = peer->readAll();
        QCOMPARE(uptime.mid(2).toHex(), QByteArray("00000006010300400004"));
        peer->write(reply(uptime, 1234));
        rejectLegacyVersion(peer);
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
        QCOMPARE(text("detector1Temperature"), QStringLiteral("-15.0"));
        QCOMPARE(text("detector1Smoke"), QStringLiteral("0.0"));
        QCOMPARE(text("detector1Co"), QStringLiteral("200.0"));
        namespace Style=DetectorReadoutStyle;
        Style::Units labels{};
        labels[Style::Temperature]={1,QString{}};
        labels[Style::Smoke]={3,QString{}};
        labels[Style::Co]={3,QStringLiteral("本地标记")};
        widget.setReadoutUnits(labels);
        QVERIFY(field->itemText(field->findData(int(Field::Temperature))).contains(QStringLiteral("摄氏度")));
        QVERIFY(field->itemText(field->findData(int(Field::Smoke))).contains(QStringLiteral("%")));
        QVERIFY(field->itemText(field->findData(int(Field::Co))).contains(QStringLiteral("本地标记")));
        QCOMPARE(text("detector1Temperature"),QStringLiteral("-15.0"));
        QCOMPARE(text("detector1Smoke"),QStringLiteral("0.0"));
        QCOMPARE(text("detector1Co"),QStringLiteral("200.0"));
        QCOMPARE(response,detectorReply(request,fixture));
        QVERIFY(snapshot.detectors[0].value(Field::Temperature)==-15);
        QVERIFY(snapshot.detectors[0].value(Field::Co)==200);
        QCOMPARE(text("detector1TemperatureFault"), QString{});
        QCOMPARE(text("detector1Alarm"), QStringLiteral("火警未知"));
        QVERIFY(!widget.findChild<QLabel *>("detector1Fault"));
        QCOMPARE(text("detector2Link"), QStringLiteral("在线"));
        QCOMPARE(widget.findChild<QLabel *>("detector2Link")->toolTip(), QStringLiteral("在线，暂无有效帧"));
        QCOMPARE(text("detector2TemperatureFault"), QStringLiteral("故障未知"));
        QCOMPARE(text("detector3Link"), QStringLiteral("已屏蔽"));
        QCOMPARE(text("detector4Temperature"), QStringLiteral("-40.0"));
        QCOMPARE(text("detector4Smoke"), QStringLiteral("516.0"));
        QCOMPARE(text("detector4Co"), Unavailable);
        QCOMPARE(text("detector4CoFault"), QStringLiteral("一氧化碳故障"));
        QCOMPARE(text("detector5Link"), QStringLiteral("离线"));
        QVERIFY(snapshot.detectors[0].value(Field::Smoke) == 0);
        QVERIFY(snapshot.detectors[1].link == LinkState::Online);
        QVERIFY(!snapshot.detectors[1].value(Field::Temperature));
        QVERIFY(!snapshot.detectors[2].value(Field::Fault));
        QVERIFY(snapshot.detectors[3].value(Field::Fault) == 5);
        QVERIFY(!snapshot.detectors[3].value(Field::Co));

        widget.setDisplayCount(2);
        QVERIFY(widget.findChild<QWidget *>("detectorCard4")->isHidden());
        detector->setCurrentIndex(3);
        field->setCurrentIndex(3);
        QCOMPARE(detector->currentData().toInt(), 3);
        QCOMPARE(field->currentData().toInt(), int(Field::Fault));
        ModbusUptimeWidget reopened;
        QCOMPARE(reopened.displayCount(), 2);

        // A display setting changes only the PC, not requests or collected slots.
        // The default UI now probes restart support; behave like legacy firmware.
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto capability = peer->readAll();
        QCOMPARE(capability.mid(2).toHex(), QByteArray("00000006010303100001"));
        peer->write(reply(capability, 1234));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto factoryCapability = peer->readAll();
        QCOMPARE(factoryCapability.mid(2).toHex(), QByteArray("00000006010303110001"));
        peer->write(reply(factoryCapability, 1234));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto nextUptime = peer->readAll();
        QCOMPARE(nextUptime.mid(2).toHex(), QByteArray("00000006010300400004"));
        peer->write(reply(nextUptime, 1235));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto nextTelemetry = peer->readAll();
        QCOMPARE(nextTelemetry.mid(2).toHex(), QByteArray("0000000601030080002a"));
        fixture.detectors[0] = {};
        peer->write(detectorReply(nextTelemetry, fixture));
        QTRY_COMPARE(snapshots.size(), qsizetype(2));
        QCOMPARE(text("detector1Link"), QStringLiteral("离线"));
        QCOMPARE(text("detector1Temperature"), QStringLiteral("-15.0"));
        QCOMPARE(text("detector1Smoke"), QStringLiteral("0.0"));
        QCOMPARE(text("detector1Alarm"), QStringLiteral("火警未知"));
        const auto next = snapshots.at(1).at(0).value<DetectorTelemetry::Snapshot>();
        QVERIFY(next.detectors[3].value(Field::Smoke) == 516);
        QCOMPARE(interruptions.size(), qsizetype(0));
        peer->disconnectFromHost();
        QTRY_COMPARE(interruptions.size(), qsizetype(1));
        QVERIFY(interruptions.at(0).at(0).toDateTime() >= next.receivedUtc);
        QCOMPARE(text("detector4Link"), QStringLiteral("离线"));
        QCOMPARE(text("detector4Temperature"), QStringLiteral("-40.0"));
        QCOMPARE(text("detector4Co"), Unavailable);
        QCOMPARE(text("detector4CoFault"), QStringLiteral("一氧化碳故障"));
        // Same IP may now lead to a replacement. Until its own sample,
        // do not combine replies with any memory belonging to the old socket.
        QTRY_VERIFY(server.hasPendingConnections());
        auto *replacement=server.nextPendingConnection();
        QTRY_COMPARE(replacement->bytesAvailable(),qint64(12));
        QCOMPARE(text("detector4Link"), QStringLiteral("未知"));
        QCOMPARE(text("detector4Temperature"), Unavailable);
        QCOMPARE(text("detector4CoFault"), QStringLiteral("故障未知"));
        QVERIFY(!start->isEnabled());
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
        QCOMPARE(request.mid(2).toHex(), QByteArray("00000006010300400004"));

        // Use the actual firmware responder, but intentionally fragment TCP delivery.
        QByteArray first = reply(request, 65538);
        QCOMPARE(first.size(), 17);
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
        QCOMPARE(request.mid(2).toHex(), QByteArray("0000000601030080002a"));
        const QByteArray unsupported = reply(request, 65539);
        QCOMPARE(unsupported.mid(7).toHex(), QByteArray("8302"));
        peer->write(unsupported);
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        request = peer->readAll();
        QCOMPARE(request.mid(2).toHex(), QByteArray("00000006010300400004"));
        peer->write(reply(request, 65539));
        QTRY_COMPARE(value->text(), QStringLiteral("65539"));
        auto *status = widget.findChild<QLabel *>("modbusBoardStatus");
        auto *faults = widget.findChild<QLabel *>("modbusBoardFaults");
        QCOMPARE(status->text(), QStringLiteral("一级报警"));
        QCOMPARE(faults->text(), QStringLiteral("BMS 通信故障"));
        peer->disconnectFromHost();
        QTRY_COMPARE(value->text(), Unavailable);
        QVERIFY(state->text().contains(QStringLiteral("数据失效")));
        QCOMPARE(status->text(), Unavailable);
        QCOMPARE(faults->text(), Unavailable);
        QVERIFY(!start->isEnabled());
        QVERIFY(state->text().contains(QStringLiteral("1 秒后重连")));
        QTRY_VERIFY(server.hasPendingConnections());
        auto *recovered = server.nextPendingConnection();
        QTRY_COMPARE(recovered->bytesAvailable(), qint64(12));
        QCOMPARE(value->text(), Unavailable);
        recovered->write(reply(recovered->readAll(), 65540));
        QTRY_COMPARE(value->text(), QStringLiteral("65540"));
    }

    void desktopBuildVersionNotInConnectionCard()
    {
        const auto version = QStringLiteral(WIDETEMP_DESKTOP_VERSION);
        const QRegularExpression threeParts(QStringLiteral(R"(^[0-9]+\.[0-9]+\.[0-9]+$)"));
        QVERIFY(threeParts.match(version).hasMatch());
        QCoreApplication::setApplicationVersion(version);
        ModbusUptimeWidget widget;
        const auto *label = widget.findChild<QLabel *>("modbusDesktopVersion");
        QVERIFY(!label);
        QVERIFY(!widget.findChild<QWidget *>("maintenanceVersionsCard"));
    }

    void displaysInstalledBootloaderVersion()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *appLabel = widget.findChild<QLabel *>("modbusAppVersion");
        auto *bootLabel = widget.findChild<QLabel *>("modbusBootVersion");
        QVERIFY(appLabel && bootLabel);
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
                                       request.size(), 12, 10000, &boot, &counters, bytes), sizeof(bytes));
        peer->write(reinterpret_cast<const char *>(bytes), sizeof(bytes));
        QTRY_COMPARE(appLabel->text(), QStringLiteral("1.0.0"));
        QTRY_COMPARE(bootLabel->text(), QStringLiteral("12.34.56"));
        peer->disconnectFromHost();
        QTRY_COMPARE(appLabel->text(), QStringLiteral("未读取"));
        QTRY_COMPARE(bootLabel->text(), QStringLiteral("未读取"));

        // Verify non-10000 packed decimal version formatting (e.g. 101 -> 0.1.1).
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 4000);
        peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 13));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const QByteArray request2 = peer->readAll();
        QCOMPARE(modbus_versioned_reply(reinterpret_cast<const uint8_t *>(request2.constData()),
                                       request2.size(), 13, 101, &boot, &counters, bytes), sizeof(bytes));
        peer->write(reinterpret_cast<const char *>(bytes), sizeof(bytes));
        QTRY_COMPARE(appLabel->text(), QStringLiteral("0.1.1"));
        widget.findChild<QPushButton *>("modbusUptimeDisconnect")->click();
        QCOMPARE(appLabel->text(), QStringLiteral("未读取"));
    }

    void connectAndDisconnectKeepScrollAtTop()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        widget.resize(640, 480);
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        auto *scroll = widget.findChild<QScrollArea *>("maintenanceOverviewScroll");
        auto *connectButton = widget.findChild<QPushButton *>("modbusUptimeConnect");
        auto *disconnectButton = widget.findChild<QPushButton *>("modbusUptimeDisconnect");
        QVERIFY(scroll && connectButton && disconnectButton);
        QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
        QCOMPARE(scroll->verticalScrollBar()->value(), 0);

        connectButton->setFocus(Qt::TabFocusReason);
        QTest::mouseClick(connectButton, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(scroll->verticalScrollBar()->value(), 0);
        QVERIFY(disconnectButton->hasFocus());

        QTest::mouseClick(disconnectButton, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(scroll->verticalScrollBar()->value(), 0);
        QVERIFY(connectButton->hasFocus());
    }

    void confirmedCommandKeepsConnectionControlsVisible_data()
    {
        QTest::addColumn<bool>("factory");
        QTest::addColumn<bool>("hadFocus");
        QTest::newRow("restart-focused") << false << true;
        QTest::newRow("restart-unfocused") << false << false;
        QTest::newRow("factory-restore-focused") << true << true;
        QTest::newRow("factory-restore-unfocused") << true << false;
    }

    void confirmedCommandKeepsConnectionControlsVisible()
    {
        QFETCH(bool, factory);
        QFETCH(bool, hadFocus);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QTcpSocket *peer = nullptr;
        QByteArray command;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            peer = server.nextPendingConnection();
            QObject::connect(peer, &QTcpSocket::readyRead, peer, [&] {
                while (peer->bytesAvailable() >= 12) {
                    const auto request = peer->read(12);
                    if (request.at(7) == 6) {
                        command = request;
                    } else if (request.mid(8, 2) == QByteArray::fromHex("0310") ||
                               request.mid(8, 2) == QByteArray::fromHex("0311")) {
                        peer->write(request.left(4) + QByteArray::fromHex("00050103020001"));
                    } else {
                        peer->write(reply(request, 123));
                    }
                }
            });
        });
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        widget.resize(640, 480);
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        widget.activateWindow();
        auto *scroll = widget.findChild<QScrollArea *>("maintenanceOverviewScroll");
        auto *connectButton = widget.findChild<QPushButton *>("modbusUptimeConnect");
        auto *disconnectButton = widget.findChild<QPushButton *>("modbusUptimeDisconnect");
        auto *button = widget.findChild<QPushButton *>(factory ? "deviceFactoryRestoreButton" : "deviceRestartButton");
        QVERIFY(scroll && connectButton && disconnectButton && button);
        QTest::mouseClick(connectButton, Qt::LeftButton);
        QTRY_VERIFY(button->isEnabled());
        QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
        if (hadFocus) {
            button->setFocus(Qt::TabFocusReason);
            QTRY_VERIFY(button->hasFocus());
        } else {
            if (auto *focused = widget.focusWidget())
                focused->clearFocus();
            scroll->verticalScrollBar()->setValue(0);
            QCoreApplication::processEvents();
            QVERIFY(!button->hasFocus());
        }
        const int initialScroll = scroll->verticalScrollBar()->value();
        QCOMPARE(initialScroll, 0);
        if (hadFocus)
            QTest::mouseClick(button, Qt::LeftButton);
        else
            button->click();
        QTRY_VERIFY(qobject_cast<QMessageBox *>(QApplication::activeModalWidget()));
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        QVERIFY(box->button(QMessageBox::Ok));
        QTest::mouseClick(box->button(QMessageBox::Ok), Qt::LeftButton);
        QTRY_VERIFY(!command.isEmpty());
        QCOMPARE(command.mid(7).toHex(), factory ? QByteArray("0603110001") : QByteArray("0603100001"));
        QCOMPARE(widget.focusWidget(), static_cast<QWidget *>(disconnectButton));
        widget.activateWindow();
        QTRY_VERIFY(disconnectButton->hasFocus());
        QCOMPARE(scroll->verticalScrollBar()->value(), initialScroll);
        QCOMPARE(peer->write(command), qint64(command.size()));
        QTRY_VERIFY(connectButton->isEnabled());
        QTRY_VERIFY(connectButton->hasFocus());
        QCOMPARE(scroll->verticalScrollBar()->value(), 0);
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

    void oneClickCoversBoardBoot()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const quint16 port = server.serverPort();
        server.close();
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, port);
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *value = widget.findChild<QLabel *>("modbusUptimeValue");
        auto *start = widget.findChild<QPushButton *>("modbusUptimeConnect");
        auto *stop = widget.findChild<QPushButton *>("modbusUptimeDisconnect");
        QElapsedTimer elapsed;
        elapsed.start();
        start->click();
        QVERIFY(state->text().contains(QStringLiteral("等待板卡上线")));
        QTest::qWait(11000);
        QVERIFY(!start->isEnabled() && stop->isEnabled());
        QCOMPARE(value->text(), Unavailable);
        QVERIFY(ModbusSession::busy(QHostAddress::LocalHost, port));

        QVERIFY(server.listen(QHostAddress::LocalHost, port));
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 4000);
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto request = peer->readAll();
        QCOMPARE(request.mid(2).toHex(), QByteArray("00000006010300400004"));
        QCOMPARE(value->text(), Unavailable);
        QVERIFY(!state->text().contains(QStringLiteral("在线")));
        const auto response = reply(request, 7);
        peer->write(response.left(8));
        QTest::qWait(60);
        QCOMPARE(value->text(), Unavailable);
        QVERIFY(!state->text().contains(QStringLiteral("在线")));
        peer->write(response.mid(8));
        QTRY_COMPARE(value->text(), QStringLiteral("7"));
        QCOMPARE(state->text(), QStringLiteral("在线，数据有效"));
        rejectLegacyVersion(peer);

        // Losing an online session must not resurrect the initial deadline.
        server.close();
        peer->disconnectFromHost();
        QTRY_VERIFY(state->text().contains(QStringLiteral("1 秒后重连")));
        QTest::qWait(qMax(0, 15500 - int(elapsed.elapsed())));
        QVERIFY(!start->isEnabled() && stop->isEnabled());
        QVERIFY(state->text().contains(QStringLiteral("重连")));
        stop->click();
    }

    void firstConnectionStopsAtDeadline()
    {
        QTcpServer silent;
        QVERIFY(silent.listen(QHostAddress::LocalHost));
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const quint16 port = server.serverPort();
        server.close();
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, port);
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *start = widget.findChild<QPushButton *>("modbusUptimeConnect");
        auto *stop = widget.findChild<QPushButton *>("modbusUptimeDisconnect");
        QElapsedTimer elapsed;
        // A peer accepting TCP but never responding shares the same total budget.
        ModbusUptimeWidget other(nullptr, QHostAddress::LocalHost, silent.serverPort());
        auto *otherState = other.findChild<QLabel *>("modbusUptimeState");
        elapsed.start();
        start->click();
        other.findChild<QPushButton *>("modbusUptimeConnect")->click();
        QTRY_VERIFY_WITH_TIMEOUT(state->text().contains(QStringLiteral("手动重试")), 17000);
        QTRY_VERIFY(otherState->text().contains(QStringLiteral("手动重试")));
        QVERIFY(otherState->text().contains(QStringLiteral("读取超时")) ||
                otherState->text().contains(QStringLiteral("未收到有效的首次读数")));
        QVERIFY(!ModbusSession::busy(QHostAddress::LocalHost, silent.serverPort()));
        QVERIFY(elapsed.elapsed() >= 14900 && elapsed.elapsed() < 17500);
        QVERIFY(state->text().contains(QStringLiteral("等待板卡上线超时")));
        QVERIFY(start->isEnabled() && !stop->isEnabled());
        QVERIFY(!ModbusSession::busy(QHostAddress::LocalHost, port));
        QVERIFY(server.listen(QHostAddress::LocalHost, port));
        QTest::qWait(1200);
        QVERIFY(!server.hasPendingConnections());
        start->click();
        QTRY_VERIFY(server.hasPendingConnections());
    }

    void cancelStartupStopsAllAttempts()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const quint16 port = server.serverPort();
        server.close();
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, port);
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *start = widget.findChild<QPushButton *>("modbusUptimeConnect");
        auto *stop = widget.findChild<QPushButton *>("modbusUptimeDisconnect");
        start->click();
        stop->click();
        QVERIFY(start->isEnabled() && !ModbusSession::busy(QHostAddress::LocalHost, port));
        start->click();
        QTRY_VERIFY(state->text().contains(QStringLiteral("秒后重试")));
        stop->click();
        QVERIFY(start->isEnabled() && !stop->isEnabled());
        QVERIFY(!ModbusSession::busy(QHostAddress::LocalHost, port));
        QVERIFY(server.listen(QHostAddress::LocalHost, port));
        QTest::qWait(1250);
        QVERIFY(!server.hasPendingConnections());
        QCOMPARE(state->text(), QStringLiteral("已断开"));
    }

    void startupRetriesStayOnOriginalTarget()
    {
        QTcpServer a, b;
        const QHostAddress second(QStringLiteral("127.0.0.2"));
        QVERIFY(a.listen(QHostAddress::LocalHost));
        const quint16 port = a.serverPort();
        a.close();
        QVERIFY(b.listen(second, port));
        QSettings settings(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("widetemp"),
                           QStringLiteral("czxmhxt"));
        const auto key = QStringLiteral("network/maintenanceTargetIp");
        const auto old = settings.value(key);
        const auto reset = qScopeGuard([&] {
            if (old.isValid()) settings.setValue(key, old);
            else settings.remove(key);
            settings.sync();
        });
        settings.setValue(key, QStringLiteral("127.0.0.1"));
        settings.sync();
        ModbusUptimeWidget widget(nullptr, {}, port);
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *start = widget.findChild<QPushButton *>("modbusUptimeConnect");
        auto *stop = widget.findChild<QPushButton *>("modbusUptimeDisconnect");
        start->click();
        QTRY_VERIFY(state->text().contains(QStringLiteral("秒后重试")));
        settings.setValue(key, second.toString());
        settings.sync();
        widget.refreshMaintenanceTarget();
        QVERIFY(ModbusSession::busy(QHostAddress::LocalHost, port));
        QVERIFY(!ModbusSession::busy(second, port));
        QVERIFY(a.listen(QHostAddress::LocalHost, port));
        QTRY_VERIFY(a.hasPendingConnections());
        QVERIFY(!b.hasPendingConnections());
        stop->click();
        QVERIFY(!ModbusSession::busy(QHostAddress::LocalHost, port));
        start->click();
        QTRY_VERIFY(b.hasPendingConnections());
        QVERIFY(ModbusSession::busy(second, port));
        stop->click();
    }

    void acceptedConnectionWithoutFirstFrameRetries()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *value = widget.findChild<QLabel *>("modbusUptimeValue");
        widget.findChild<QPushButton *>("modbusUptimeConnect")->click();

        QTRY_VERIFY(server.hasPendingConnections());
        auto *silentPeer = server.nextPendingConnection();
        QTRY_COMPARE(silentPeer->bytesAvailable(), qint64(12));
        QCOMPARE(silentPeer->readAll().mid(2).toHex(), QByteArray("00000006010300400004"));
        QCOMPARE(value->text(), Unavailable);
        QElapsedTimer read;
        read.start();
        QTRY_VERIFY(state->text().contains(QStringLiteral("读取超时")));
        QVERIFY(read.elapsed() >= 1100 && read.elapsed() < 2400);
        QVERIFY(state->text().contains(QStringLiteral("1 秒后重连")));

        QTRY_VERIFY(server.hasPendingConnections());
        auto *recovered = server.nextPendingConnection();
        QTRY_COMPARE(recovered->bytesAvailable(), qint64(12));
        QCOMPARE(value->text(), Unavailable);
        recovered->write(reply(recovered->readAll(), 29));
        QTRY_COMPARE(value->text(), QStringLiteral("29"));
        rejectLegacyVersion(recovered);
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
        QCOMPARE(board.mid(2).toHex(), QByteArray("00000006010300400004"));
        QByteArray unsupported = board.left(7);
        unsupported[5] = 3;
        unsupported += QByteArray::fromHex("8302");
        peer->write(unsupported);
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const auto uptime = peer->readAll();
        QCOMPARE(uptime.mid(2).toHex(), QByteArray("00000006010300420002"));
        peer->write(reply(uptime, 77));
        QTRY_COMPARE(widget.findChild<QLabel *>("modbusUptimeValue")->text(), QStringLiteral("77"));
        QCOMPARE(widget.findChild<QLabel *>("modbusBoardStatus")->text(), QStringLiteral("旧版固件不支持"));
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

    void olderFirmwareCanStillPollUptime()
    {
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        ModbusUptimeWidget widget(nullptr, QHostAddress::LocalHost, server.serverPort());
        auto *state = widget.findChild<QLabel *>("modbusUptimeState");
        auto *uptime = widget.findChild<QLabel *>("modbusUptimeValue");
        QVERIFY(state && uptime);
        widget.findChild<QPushButton *>("modbusUptimeConnect")->click();

        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        peer->write(reply(peer->readAll(), 123));
        QTRY_COMPARE(uptime->text(), QStringLiteral("123"));
        rejectLegacyVersion(peer);
        QCOMPARE(state->text(), QStringLiteral("在线，数据有效"));

        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const QByteArray detectorProbe = peer->readAll();
        QCOMPARE(detectorProbe.mid(2).toHex(), QByteArray("0000000601030080002a"));
        peer->write(reply(detectorProbe, 124));
        QTRY_COMPARE(peer->bytesAvailable(), qint64(12));
        const QByteArray nextUptime = peer->readAll();
        QCOMPARE(nextUptime.mid(2).toHex(), QByteArray("00000006010300400004"));
        peer->write(reply(nextUptime, 124));
        QTRY_COMPARE(uptime->text(), QStringLiteral("124"));
    }

};

QTEST_MAIN(ModbusUptimeWidgetTest)
#include "widget_test.moc"
