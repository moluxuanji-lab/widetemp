// SPDX-License-Identifier: GPL-3.0-or-later
#include "deviceconfigdraftwidget.h"
extern "C" {
#include "modbus_uptime_protocol.h"
}
#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QTimer>

#undef NDEBUG
#include <cassert>

namespace {
int writes = 0;
uint8_t configured = 'A';
uint8_t result = 0;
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
    QTcpServer server;
    assert(server.listen(QHostAddress::LocalHost));
    bool support = false;
    bool mismatch = false;

    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *peer = server.nextPendingConnection();
        assert(peer != nullptr);
        QObject::connect(peer, &QTcpSocket::disconnected, peer, &QObject::deleteLater);
        QObject::connect(peer, &QTcpSocket::readyRead, peer, [&, peer] {
            while (peer->bytesAvailable() >= 12) {
                auto pdu = peer->read(12);
                uint8_t response[MODBUS_CONFIG_RESPONSE_CAPACITY]{};
                const auto rx = reinterpret_cast<const uint8_t *>(pdu.constData());
                const auto reported = mismatch ? uint8_t('A') : configured;
                const auto n = modbus_config_reply_with_writer(rx, pdu.size(), 42,
                                reported, 'A', support ? persist : nullptr, response);
                assert(n >= 9);
                const QByteArray bytes(reinterpret_cast<const char *>(response), qsizetype(n));
                assert(peer->write(bytes.left(5)) == 5);
                QTimer::singleShot(10, peer, [peer, bytes] {
                    assert(peer->write(bytes.mid(5)) == bytes.size() - 5);
                });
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
}
