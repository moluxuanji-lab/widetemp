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
#include <QTimer>

#undef NDEBUG
#include <cassert>

namespace {
int writes = 0;
uint8_t configured = 'A';
uint8_t result = 0;
ConfigStore full = config_store_default;
int fullWrites = 0;
ConfigStoreResult fullReadResult = CONFIG_STORE_OK;
ConfigStoreResult loadFull(ConfigStore *c) { *c = full; return fullReadResult; }
ConfigStoreResult saveFull(const ConfigStore *c) { ++fullWrites; full = *c; return CONFIG_STORE_OK; }
uint8_t persist(uint8_t node)
{
    ++writes;
    if (!result)
        configured = node;
    return result;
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
        Position legacyValue = Position::A;
        assert(!load(file, legacyValue, error) && legacyValue == Position::A);
        assert(save(legacy, Position::B, error));
        assert(!loadFull(legacy, actual, error) && expected == actual);
        assert(load(legacy, legacyValue, error) && legacyValue == Position::B);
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
    bool support = false, fullSupport = false;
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
                const auto reported = mismatch ? uint8_t('A') : configured;
                auto n = fullSupport ? config_store_reply(rx, pdu.size(), loadFull, saveFull, response) : 0;
                modbus_uptime_counters counters{};
                if (n == 0) n = modbus_config_reply_with_writer(rx, pdu.size(), 42,
                                reported, 'A', support ? persist : nullptr, &counters, response);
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
    auto *read = view.findChild<QPushButton *>("configReadDevice");
    auto *write = view.findChild<QPushButton *>("configWriteDevice");
    auto *restore = view.findChild<QPushButton *>("configRestoreDevice");
    auto *choice = view.findChild<QComboBox *>("configPosition");
    auto *status = view.findChild<QLabel *>("configDeviceSnapshot");
    assert(read && write && restore && choice && status);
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
    assert(done() && choice->currentIndex() == 1 && !write->isEnabled() && !restore->isEnabled());
    support = true;
    read->click();
    assert(done() && write->isEnabled() && restore->isEnabled());

    choice->setCurrentIndex(2);
    write->click();
    assert(done() && writes == 1 && configured == 'B');
    assert(status->text().contains(QStringLiteral("已保存并读回确认")));
    assert(status->text().contains(QStringLiteral("重启后生效")));

    select(QMessageBox::Cancel);
    restore->click();
    assert(writes == 1 && configured == 'B');
    select(QMessageBox::Yes);
    restore->click();
    assert(done() && writes == 2 && configured == 'A' && choice->currentIndex() == 1);
    assert(!status->text().contains(QStringLiteral("重启后生效")));

    mismatch = true;
    choice->setCurrentIndex(2);
    write->click();
    assert(done() && writes == 3 && configured == 'B' && !write->isEnabled());
    assert(!status->text().contains(QStringLiteral("已保存并读回确认")));

    mismatch = false;
    read->click();
    assert(done() && write->isEnabled());
    result = 4;
    choice->setCurrentIndex(1);
    write->click();
    assert(done() && writes == 4 && configured == 'B' && !write->isEnabled());
    assert(status->text().contains(QStringLiteral("未能确认持久化")));
    fullSupport = true;
    fullReadResult = CONFIG_STORE_INVALID;
    read->click();
    assert(done() && !write->isEnabled() && !restore->isEnabled());
    assert(status->text().contains(QStringLiteral("原有配置缺失或无效")));
    fullReadResult = CONFIG_STORE_OK;
    read->click();
    assert(done() && write->isEnabled());
    auto *smoke = view.findChild<QSpinBox *>("configField0");
    assert(smoke && smoke->value() == 300);
    smoke->setValue(520);
    choice->setCurrentIndex(2);
    wholeAckDelay = 16000;
    write->click();
    assert(QTest::qWaitFor([]{ return fullWrites == 1; }, 2500));
    assert(status->text().contains(QStringLiteral("等待设备确认")));
    assert(!read->isEnabled() && !write->isEnabled() && !restore->isEnabled());
    assert(QTest::qWaitFor([&]{ return read->isEnabled(); }, 21000));
    assert(fullWrites == 1 && full.node == 'B' && full.smoke == 520);
    wholeAckDelay = 0;
    assert(status->text().contains(QStringLiteral("整组配置已保存并读回确认")));
    select(QMessageBox::Cancel);
    restore->click();
    assert(fullWrites == 1);
    select(QMessageBox::Yes);
    restore->click();
    assert(done() && fullWrites == 2 && full.node == 'A' && full.smoke == 300);
    dropWholeAck = true;
    write->click();
    assert(done() && fullWrites == 3 && !write->isEnabled() && !restore->isEnabled());
    assert(status->text().contains(QStringLiteral("写入结果未知")));
    assert(status->text().contains(QStringLiteral("请先读取设备")));
    dropWholeAck = false;
    read->click();
    assert(done() && fullWrites == 3 && write->isEnabled());
    assert(writes == 4);
}
