// SPDX-License-Identifier: GPL-3.0-or-later
#include "deviceconfigdraftwidget.h"
#include "deviceconfigdraft.h"
extern "C" {
#include "modbus_uptime_protocol.h"
#include "config_store.h"
}
#include <QApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QComboBox>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QSpinBox>
#include <QSettings>
#include <QTimer>

#undef NDEBUG
#include <cassert>

namespace {
ConfigStore full = config_store_default;
int fullWrites = 0;
ConfigStoreResult fullReadResult = CONFIG_STORE_OK;
ConfigStoreResult loadFull(ConfigStore *c) { *c = full; return fullReadResult; }
ConfigStoreResult fullWriteResult = CONFIG_STORE_OK;
ConfigStoreResult saveFull(const ConfigStore *c)
{
    ++fullWrites;
    if (fullWriteResult == CONFIG_STORE_OK)
        full = *c;
    return fullWriteResult;
}
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    {
        using namespace DeviceConfigDraft;
        QTemporaryDir dir;
        assert(dir.isValid());
        const auto file = dir.filePath("group.wdcfg.json");
        const auto legacy = dir.filePath("legacy.wdcfg.json");
        FullConfig expected{'B', 520, 41, 152, 0, 131, 1, 3, 22}, actual{};
        QString error;
        assert(saveFull(file, expected, error));
        assert(loadFull(file, actual, error) && expected == actual);
        QFile legacyDraft(legacy);
        assert(legacyDraft.open(QIODevice::WriteOnly));
        assert(legacyDraft.write(R"({"schema":"widetemp-device-draft","version":1,"businessEthernetPosition":"B"})") > 0);
        legacyDraft.close();
        assert(!loadFull(legacy, actual, error) && expected == actual);
        auto invalid = expected;
        invalid[3] = invalid[2];
        assert(!saveFull(file, invalid, error));
        assert(loadFull(file, actual, error) && expected == actual);
        QFile edited(file);
        assert(edited.open(QIODevice::ReadOnly));
        const auto corrupted = edited.readAll().replace(": 22", ": 22.5");
        edited.close();
        assert(edited.open(QIODevice::WriteOnly | QIODevice::Truncate));
        assert(edited.write(corrupted) == corrupted.size());
        edited.close();
        assert(!loadFull(file, actual, error) && expected == actual);
    }

    QTcpServer server;
    assert(server.listen(QHostAddress::LocalHost));
    bool fullSupport = false;
    int requests = 0;
    int wholeAckDelay = 0;
    bool dropWholeAck = false;
    bool mismatch = false;

    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *peer = server.nextPendingConnection();
        assert(peer != nullptr);
        QObject::connect(peer, &QTcpSocket::disconnected, peer, &QObject::deleteLater);
        QObject::connect(peer, &QTcpSocket::readyRead, peer, [&, peer] {
            while (peer->bytesAvailable() >= 12) {
                auto prefix = peer->peek(7);
                const auto len = modbus_uptime_request_size(reinterpret_cast<const uint8_t *>(prefix.constData()));
                assert(len != 0);
                if (peer->bytesAvailable() < qint64(len))
                    return;
                auto pdu = peer->read(len);
                uint8_t response[CONFIG_STORE_REPLY_CAPACITY]{};
                const auto rx = reinterpret_cast<const uint8_t *>(pdu.constData());
                assert(pdu.at(7) == 3 || pdu.at(7) == 16);
                assert(pdu.at(8) == 1 && pdu.at(9) == 0x10);
                ++requests;
                auto n = fullSupport ? config_store_reply(rx, pdu.size(), loadFull, saveFull, response) : 0;
                if (!fullSupport) {
                    assert(pdu.at(7) == 3);
                    const QByteArray unsupported = pdu.left(7) + QByteArray::fromHex("8302");
                    QByteArray reply = unsupported;
                    reply[4] = 0;
                    reply[5] = 3;
                    assert(peer->write(reply) == reply.size());
                    continue;
                }
                if (mismatch && pdu.at(7) == 3 && n == 27)
                    response[26] ^= 1;
                assert(n >= 9);
                const QByteArray bytes(reinterpret_cast<const char *>(response), qsizetype(n));
                const bool wholeWrite = pdu.at(7) == 16;
                if (wholeWrite && dropWholeAck) {
                    peer->disconnectFromHost();
                    return;
                }
                const auto respond = [peer, bytes] {
                    assert(peer->write(bytes.left(5)) == 5);
                    QTimer::singleShot(10, peer, [peer, bytes] {
                        assert(peer->write(bytes.mid(5)) == bytes.size() - 5);
                    });
                };
                if (wholeWrite && wholeAckDelay > 0)
                    QTimer::singleShot(wholeAckDelay, Qt::PreciseTimer, peer, respond);
                else
                    respond();
            }
        });
    });

    DeviceConfigDraftWidget view(nullptr, QHostAddress::LocalHost, server.serverPort());
    view.resize(640, 480);
    view.show();
    QCoreApplication::processEvents();
    auto *loadDraft = view.findChild<QPushButton *>("configLoadDraft");
    auto *saveDraft = view.findChild<QPushButton *>("configSaveDraft");
    assert(loadDraft && saveDraft && loadDraft->isEnabled() && !saveDraft->isEnabled());
    assert(loadDraft->size() == saveDraft->size());
    assert(loadDraft->geometry().top() == saveDraft->geometry().top());
    assert(requests == 0);
    auto *read = view.findChild<QPushButton *>("configReadDevice");
    auto *write = view.findChild<QPushButton *>("configWriteDevice");
    auto *restore = view.findChild<QPushButton *>("configRestoreDevice");
    auto *status = view.findChild<QLabel *>("configDeviceSnapshot");
    assert(read && write && restore && status);
    assert(view.findChild<QComboBox *>("configPosition") == nullptr);
    assert(view.findChild<QSpinBox *>("configField6") == nullptr);
    const auto done = [&] { return QTest::qWaitFor([&] { return read->isEnabled(); }, 2500); };
    const auto select = [](QMessageBox::StandardButton button) {
        QTimer::singleShot(0, [button] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            assert(box != nullptr);
            assert(box->button(button) != nullptr);
            box->button(button)->click();
        });
    };

    read->click();
    assert(done() && requests == 1 && fullWrites == 0);
    assert(!write->isEnabled() && !restore->isEnabled());
    assert(status->text().contains(QStringLiteral("不支持整组配置")));
    fullSupport = true;
    fullReadResult = CONFIG_STORE_BUSY;
    read->click();
    assert(done() && !write->isEnabled() && !restore->isEnabled() && fullWrites == 0);
    assert(status->text().contains(QStringLiteral("设备忙，请稍后重新读取")));
    fullReadResult = CONFIG_STORE_INVALID;
    read->click();
    assert(done() && !write->isEnabled() && !restore->isEnabled());
    assert(status->text().contains(QStringLiteral("原有配置缺失或无效")));
    fullReadResult = CONFIG_STORE_OK;
    read->click();
    assert(done() && write->isEnabled());
    assert(status->text() == QStringLiteral("已读取当前整组配置，尚未验证是否已保存。"));
    auto *smoke = view.findChild<QSpinBox *>("configField0");
    auto *brightness = view.findChild<QSpinBox *>("configField5");
    assert(smoke && smoke->value() == 300 && smoke->maximumWidth() <= 160);
    assert(brightness && brightness->value() == 7 && brightness->maximumWidth() <= 160);
    smoke->setValue(520);
    brightness->setValue(45);
    // Cancel write confirmation -> no FC16 sent.
    select(QMessageBox::Cancel);
    write->click();
    assert(fullWrites == 0);
    // Confirm write -> FC16 sent and read back.
    wholeAckDelay = 16000;
    select(QMessageBox::Yes);
    write->click();
    assert(QTest::qWaitFor([]{ return fullWrites == 1; }, 2500));
    assert(status->text().contains(QStringLiteral("等待设备确认")));
    assert(!read->isEnabled() && !write->isEnabled() && !restore->isEnabled());
    assert(QTest::qWaitFor([&]{ return read->isEnabled(); }, 21000));
    assert(fullWrites == 1 && full.node == 'A' && full.cabinet == 1 && full.smoke == 520 && full.brightness == 45);
    wholeAckDelay = 0;
    assert(status->text().contains(QStringLiteral("整组配置已保存并读回确认")));
    select(QMessageBox::Cancel);
    restore->click();
    assert(fullWrites == 1);
    select(QMessageBox::Yes);
    restore->click();
    assert(done() && fullWrites == 2 && full.node == 'A' && full.cabinet == 1 && full.smoke == 300 && full.brightness == 7);
    dropWholeAck = true;
    select(QMessageBox::Yes);
    write->click();
    assert(done() && fullWrites == 3 && !write->isEnabled() && !restore->isEnabled());
    assert(status->text().contains(QStringLiteral("写入结果未知")));
    assert(status->text().contains(QStringLiteral("请先读取设备")));
    dropWholeAck = false;
    read->click();
    assert(done() && fullWrites == 3 && write->isEnabled());
    mismatch = true;
    select(QMessageBox::Yes);
    write->click();
    assert(done() && fullWrites == 4 && !write->isEnabled());
    assert(!status->text().contains(QStringLiteral("已保存并读回确认")));
    mismatch = false;
    read->click();
    assert(done() && write->isEnabled());
    fullWriteResult = CONFIG_STORE_IO_ERROR;
    select(QMessageBox::Yes);
    write->click();
    assert(done() && fullWrites == 5 && !write->isEnabled());
    assert(status->text().contains(QStringLiteral("未能确认持久化")));

    QTemporaryDir settings;
    assert(settings.isValid());
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
    assert(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
    fullWriteResult=CONFIG_STORE_OK;
    DeviceConfigDraftWidget configured(nullptr,QHostAddress{},server.serverPort());
    auto *cfgRead=configured.findChild<QPushButton *>("configReadDevice");
    auto *cfgWrite=configured.findChild<QPushButton *>("configWriteDevice");
    auto *cfgStatus=configured.findChild<QLabel *>("configDeviceSnapshot");
    assert(cfgRead&&cfgWrite&&cfgStatus);
    cfgRead->click();
    assert(QTest::qWaitFor([&]{return cfgWrite->isEnabled();},2500));
    QTcpServer other;
    assert(other.listen(QHostAddress(QStringLiteral("127.0.0.2")),server.serverPort()));
    assert(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.2")).isEmpty());
    cfgWrite->click();
    assert(fullWrites==5&&!other.hasPendingConnections()&&!cfgWrite->isEnabled());
    assert(cfgStatus->text().contains(QStringLiteral("请先读取新设备")));
    cfgRead->click();
    assert(QTest::qWaitFor([&]{return other.hasPendingConnections();},2500));
    auto *peer=other.nextPendingConnection();
    assert(QTest::qWaitFor([&]{return peer->bytesAvailable()==12;},2500));
    assert(peer->readAll().mid(7).toHex()==QByteArray("0301100009"));
    peer->abort();
    assert(fullWrites==5);

    read->click();
    assert(done() && write->isEnabled());
    fullReadResult = CONFIG_STORE_BUSY;
    select(QMessageBox::Yes);
    write->click();
    assert(done() && fullWrites == 6 && !write->isEnabled() && !restore->isEnabled());
    assert(status->text().contains(QStringLiteral("读回时设备忙")));
    assert(status->text().contains(QStringLiteral("勿直接重写")));
    assert(!saveDraft->isEnabled());

    // Draft overwrite confirmation: keeping draft preserves edits; accepting overwrites.
    auto selectAsync = [](QMessageBox::StandardButton button) {
        auto *timer = new QTimer;
        QObject::connect(timer, &QTimer::timeout, timer, [timer, button] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                assert(box->button(button) != nullptr);
                timer->stop();
                timer->deleteLater();
                box->button(button)->click();
            }
        });
        timer->start(5);
    };
    fullReadResult = CONFIG_STORE_OK;
    full.smoke = 300;
    read->click();
    assert(done() && write->isEnabled() && saveDraft->isEnabled());
    smoke->setValue(410);
    full.smoke = 333;
    selectAsync(QMessageBox::Cancel); // 保留草稿
    read->click();
    assert(done() && smoke->value() == 410);
    assert(status->text().contains(QStringLiteral("保留当前草稿")));
    selectAsync(QMessageBox::Yes); // 覆盖为设备值
    read->click();
    assert(done() && smoke->value() == 333);
}
