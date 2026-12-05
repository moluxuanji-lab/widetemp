// SPDX-License-Identifier: GPL-3.0-or-later
#include "deviceconfigdraftwidget.h"
#include "deviceconfigdraft.h"

#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QTimer>

namespace {
quint16 word(const QByteArray &bytes, int offset)
{
    return (quint16(static_cast<quint8>(bytes.at(offset))) << 8)
           | static_cast<quint8>(bytes.at(offset + 1));
}
}

DeviceConfigDraftWidget::DeviceConfigDraftWidget(QWidget *parent, QHostAddress address, quint16 port)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    auto *device = new QGroupBox(tr("设备"), this);
    auto *deviceLayout = new QVBoxLayout(device);
    auto *notice = new QLabel(
        tr("写入仅在支持的隔离台架固件上可用。读取前请先断开运行时间页。"), device);
    notice->setWordWrap(true);
    deviceLayout->addWidget(notice);
    auto *position = new QComboBox(device);
    position->setObjectName(QStringLiteral("configPosition"));
    position->addItems({tr("未选择"), QStringLiteral("A"), QStringLiteral("B")});
    auto *positionLayout = new QFormLayout;
    positionLayout->addRow(tr("业务以太网位置"), position);
    deviceLayout->addLayout(positionLayout);
    auto *buttons = new QHBoxLayout;
    auto *read = new QPushButton(tr("读取"), device);
    auto *write = new QPushButton(tr("写入"), device);
    auto *restore = new QPushButton(tr("恢复默认"), device);
    read->setObjectName(QStringLiteral("configReadDevice"));
    write->setObjectName(QStringLiteral("configWriteDevice"));
    restore->setObjectName(QStringLiteral("configRestoreDevice"));
    for (auto *button : {read, write, restore})
        buttons->addWidget(button);
    write->setEnabled(false);
    restore->setEnabled(false);
    deviceLayout->addLayout(buttons);
    auto *snapshot = new QLabel(tr("尚未读取设备"), device);
    snapshot->setObjectName(QStringLiteral("configDeviceSnapshot"));
    snapshot->setWordWrap(true);
    deviceLayout->addWidget(snapshot);
    layout->addWidget(device);

    // A read negotiates write support. Each write is echoed by the device
    // after durable storage and is followed by a separately identified read.
    const auto transact = [this, read, write, restore, snapshot, position, address, port]
                          (int command) {
        auto *socket = new QTcpSocket(this);
        auto *deadline = new QTimer(socket);
        deadline->setSingleShot(true);
        socket->setReadBufferSize(16);
        const auto id = static_cast<quint16>(QRandomGenerator::global()->generate());
        for (auto *button : {read, write, restore})
            button->setEnabled(false);
        position->setEnabled(false);
        snapshot->setText(command < 0 ? tr("正在读取设备…") : tr("正在写入设备…"));

        const auto finish = [this, read, write, restore, snapshot, position, socket, deadline]
                            (const QString &text, bool canWrite = false, quint16 configured = 0) {
            deadline->stop();
            socket->disconnect(this);
            socket->abort();
            socket->deleteLater();
            if (configured != 0)
                position->setCurrentIndex(configured == 'A' ? 1 : 2);
            position->setEnabled(true);
            read->setEnabled(true);
            write->setEnabled(canWrite);
            restore->setEnabled(canWrite);
            snapshot->setText(text);
        };
        const auto send = [socket](quint16 tid, int value) {
            auto request = QByteArray::fromHex(value < 0 ? "000000000006010301000003"
                                                         : "000000000006010601030000");
            request[0] = static_cast<char>(tid >> 8);
            request[1] = static_cast<char>(tid);
            if (value >= 0)
                request[11] = static_cast<char>(value);
            return socket->write(request) == request.size();
        };
        const auto ioFailure = [this, finish, command] {
            finish(command < 0 ? tr("读取失败，请检查维护连接后重试。")
                               : tr("未能确认写入结果。请先读取设备，不要直接重试写入。"));
        };
        connect(deadline, &QTimer::timeout, this, ioFailure);
        connect(socket, &QTcpSocket::connected, this, [id, command, send, ioFailure] {
            if (!send(id, command))
                ioFailure();
        });
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        connect(socket, &QTcpSocket::errorOccurred, this, [ioFailure](QAbstractSocket::SocketError) {
#else
        connect(socket, QOverload<QAbstractSocket::SocketError>::of(&QTcpSocket::error), this,
                [ioFailure](QAbstractSocket::SocketError) {
#endif
            ioFailure();
        });
        connect(socket, &QTcpSocket::readyRead, this,
                [this, socket, id, finish, send, ioFailure, command,
                 awaitingWrite = command >= 0, bytes = QByteArray{}]() mutable {
            bytes += socket->read(16 - bytes.size());
            if (bytes.size() < 7)
                return;
            const auto length = word(bytes, 4);
            const auto expectedId = static_cast<quint16>(id + (command >= 0 && !awaitingWrite));
            const auto successLength = awaitingWrite ? 6 : 9;
            if (word(bytes, 0) != expectedId || word(bytes, 2) != 0 || bytes.at(6) != 1 ||
                (length != 3 && length != successLength) || bytes.size() > 6 + length) {
                ioFailure();
                return;
            }
            if (bytes.size() < 6 + length)
                return;
            if (length == 3) {
                if (awaitingWrite && static_cast<quint8>(bytes.at(7)) == 0x86) {
                    const auto code = static_cast<quint8>(bytes.at(8));
                    finish(code == 6 ? tr("设备忙，请读取后再操作。")
                                     : tr("设备拒绝写入或未能确认持久化，请重新读取。"));
                } else if (command < 0 && static_cast<quint8>(bytes.at(7)) == 0x83 &&
                           bytes.at(8) == 2) {
                    finish(tr("此固件不支持读取配置快照。"));
                } else {
                    ioFailure();
                }
                return;
            }
            if (awaitingWrite) {
                if (bytes.at(7) != 6 || word(bytes, 8) != 0x0103 ||
                    word(bytes, 10) != static_cast<quint16>(command)) {
                    ioFailure();
                    return;
                }
                awaitingWrite = false;
                bytes.clear();
                if (!send(static_cast<quint16>(id + 1), -1))
                    ioFailure();
                return;
            }
            const auto schema = word(bytes, 9);
            if (bytes.at(7) != 3 || bytes.at(8) != 6 || (schema != 1 && schema != 2)) {
                ioFailure();
                return;
            }
            const auto configured = word(bytes, 11);
            const auto active = word(bytes, 13);
            const auto valid = [](quint16 value) { return value == 0 || value == 'A' || value == 'B'; };
            if (!valid(configured) || !valid(active) ||
                (command >= 0 && (schema != 2 || configured != (command == 0 ? 'A' : command)))) {
                ioFailure();
                return;
            }
            const auto label = [this](quint16 value) {
                return value == 0 ? tr("未报告") : QString(QChar(value));
            };
            QString result = tr("设备配置：%1\n当前生效：%2").arg(label(configured), label(active));
            if (command >= 0)
                result.prepend(tr("已保存并读回确认。\n"));
            if (configured != 0 && active != 0 && configured != active)
                result += tr("\n重启后生效。");
            finish(result, schema == 2, configured);
        });
        deadline->start(3000);
        socket->connectToHost(address, port);
    };
    connect(read, &QPushButton::clicked, this, [transact] { transact(-1); });
    connect(write, &QPushButton::clicked, this, [transact, position] {
        if (position->currentIndex() != 0)
            transact(position->currentIndex() == 1 ? 'A' : 'B');
    });
    connect(restore, &QPushButton::clicked, this, [this, transact] {
        if (QMessageBox::question(this, tr("恢复默认"), tr("将业务以太网位置恢复为默认值？"),
                                  QMessageBox::Yes | QMessageBox::Cancel,
                                  QMessageBox::Cancel) == QMessageBox::Yes)
            transact(0);
    });

    auto *local = new QGroupBox(tr("配置文件"), this);
    auto *localLayout = new QFormLayout(local);
    auto *load = new QPushButton(tr("载入"), local);
    auto *save = new QPushButton(tr("保存"), local);
    save->setEnabled(false);
    localLayout->addRow(load, save);
    auto *status = new QLabel(tr("载入文件不会写入设备。"), local);
    status->setWordWrap(true);
    localLayout->addRow(status);
    layout->addWidget(local);
    layout->addStretch();

    connect(position, qOverload<int>(&QComboBox::currentIndexChanged), this, [save, status](int index) {
        save->setEnabled(index != 0);
        status->setText(tr("本机草稿未保存。"));
    });
    connect(load, &QPushButton::clicked, this, [this, position, status] {
        const QString path = QFileDialog::getOpenFileName(this, tr("载入本机配置草稿"), {},
                                                        tr("Widetemp 草稿 (*.wdcfg.json)"));
        if (path.isEmpty())
            return;
        QString error;
        DeviceConfigDraft::Position next{};
        if (!DeviceConfigDraft::load(path, next, error)) {
            QMessageBox::warning(this, tr("载入失败"), error);
            return;
        }
        position->setCurrentIndex(next == DeviceConfigDraft::Position::A ? 1 : 2);
        status->setText(tr("已载入本机草稿，未写入设备。"));
    });
    connect(save, &QPushButton::clicked, this, [this, position, status] {
        if (position->currentIndex() == 0)
            return;
        QFileDialog dialog(this, tr("保存本机配置草稿"), {}, tr("Widetemp 草稿 (*.wdcfg.json)"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(QStringLiteral("wdcfg.json"));
        if (dialog.exec() != QDialog::Accepted)
            return;
        QString error;
        const auto value = position->currentIndex() == 1 ? DeviceConfigDraft::Position::A
                                                         : DeviceConfigDraft::Position::B;
        if (!DeviceConfigDraft::save(dialog.selectedFiles().constFirst(), value, error)) {
            QMessageBox::warning(this, tr("保存失败"), error);
            return;
        }
        status->setText(tr("已保存本机草稿，未写入设备。"));
    });
}
