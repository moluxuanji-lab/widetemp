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
#include <QSpinBox>
#include <array>
#include <memory>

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
    auto *full = new QWidget(device);
    auto *fullLayout = new QFormLayout(full);
    const std::array<QString, 7> names{tr("烟雾阈值"), tr("一级温度阈值"), tr("二级温度阈值"),
        tr("探测器屏蔽位图"), tr("BMS 屏蔽"), tr("电池柜编号"), tr("亮度")};
    const std::array<int, 7> lo{1, 1, 1, 0, 0, 1, 0}, hi{520, 200, 200, 255, 1, 3, 100};
    const std::array<int, 7> offsets{1, 2, 3, 5, 6, 7, 8};
    std::array<QSpinBox *, 7> fields{};
    for (size_t i = 0; i < fields.size(); ++i) {
        fields[i] = new QSpinBox(full);
        fields[i]->setRange(lo[i], hi[i]);
        fields[i]->setObjectName(QStringLiteral("configField%1").arg(static_cast<int>(i)));
        fullLayout->addRow(names[i], fields[i]);
    }
    full->hide();
    deviceLayout->addWidget(full);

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

    using Batch = DeviceConfigDraft::FullConfig;
    const auto valid = DeviceConfigDraft::validFull;
    auto showingFull = std::make_shared<bool>(false);
    auto mode = std::make_shared<int>(0); // 1 = legacy read-only, 2 = A/B, 3 = whole configuration
    auto transact = [=](int command, Batch values) {
        const bool writing = command >= 0, batch = writing && *mode == 3;
        constexpr int readDeadlineMs = 3000;
        constexpr int wholeWriteDeadlineMs = 60000;
        *mode = 0;
        auto *sock = new QTcpSocket(this);
        auto *timer = new QTimer(sock);
        timer->setSingleShot(true);
        sock->setReadBufferSize(32);
        for (auto *button : {read, write, restore})
            button->setEnabled(false);
        position->setEnabled(false);
        full->setEnabled(false);
        snapshot->setText(batch ? tr("正在保存整组配置，等待设备确认。")
                                : writing ? tr("正在写入设备…") : tr("正在读取设备…"));
        const auto finish = [=](const QString &message, int capability = 0) {
            timer->stop();
            sock->disconnect(this);
            sock->abort();
            sock->deleteLater();
            *mode = capability;
            *showingFull = capability == 3;
            full->setVisible(*showingFull);
            full->setEnabled(capability == 3);
            position->setEnabled(true);
            read->setEnabled(true);
            write->setEnabled(capability >= 2);
            restore->setEnabled(capability >= 2);
            snapshot->setText(message);
        };
        const auto fail = [=] {
            finish(writing ? tr("写入结果未知，设备可能已保存。请先读取设备，勿直接重写。")
                           : tr("读取失败，请检查维护连接后重试。"));
        };
        struct Frame { quint16 tid; QByteArray request, received; };
        auto frame = std::make_shared<Frame>();
        frame->tid = static_cast<quint16>(QRandomGenerator::global()->generate());
        auto send = [=](QByteArray request) {
            request[0] = static_cast<char>(frame->tid >> 8);
            request[1] = static_cast<char>(frame->tid++);
            frame->request = request;
            frame->received.clear();
            return sock->write(request) == request.size();
        };
        const auto wholeRead = QByteArray::fromHex("000000000006010301100009");
        const auto oldRead = QByteArray::fromHex("000000000006010301000003");
        connect(sock, &QTcpSocket::connected, this, [=] {
            auto request = wholeRead;
            if (batch) {
                request = QByteArray::fromHex("00000000001901100110000912");
                for (quint16 value : values) {
                    request += static_cast<char>(value >> 8);
                    request += static_cast<char>(value);
                }
            } else if (writing) {
                request = QByteArray::fromHex("000000000006010601030000");
                request[11] = static_cast<char>(command);
            }
            if (!send(request))
                fail();
            else if (batch)
                timer->start(wholeWriteDeadlineMs);
        });
        connect(timer, &QTimer::timeout, this, fail);
        connect(sock, &QTcpSocket::errorOccurred, this, [=](QAbstractSocket::SocketError) { fail(); });
        connect(sock, &QTcpSocket::readyRead, this, [=] {
            frame->received += sock->read(32 - frame->received.size());
            const QByteArray &bytes = frame->received, &request = frame->request;
            if (bytes.size() < 7 || request.size() < 12)
                return;
            const auto length = word(bytes, 4);
            const auto function = static_cast<quint8>(request.at(7));
            const bool whole = word(request, 8) == 0x0110;
            const auto expected = function != 3 ? 6 : whole ? 21 : 9;
            if (word(bytes, 0) != word(request, 0) || word(bytes, 2) != 0 || bytes.at(6) != 1 ||
                (length != 3 && length != expected) || bytes.size() > length + 6) {
                fail();
                return;
            }
            if (bytes.size() < length + 6)
                return;
            const auto response = static_cast<quint8>(bytes.at(7));
            if (length == 3) {
                if (response != (function | 0x80)) { fail(); return; }
                if (!writing && function == 3 && whole && bytes.at(8) == 2) {
                    if (!send(oldRead)) fail();
                } else if (!writing && whole && bytes.at(8) == 3)
                    finish(tr("设备原有配置缺失或无效。请先核对设备配置，禁止写入。"));
                else if (writing && bytes.at(8) == 6)
                    finish(tr("设备忙，请读取后再操作。"));
                else if (writing && function != 3)
                    finish(tr("设备拒绝写入或未能确认持久化，请重新读取。"));
                else if (!writing && !whole && bytes.at(8) == 2)
                    finish(tr("此固件不支持读取配置快照。"));
                else
                    fail();
                return;
            }
            if (response != function) { fail(); return; }
            if (function != 3) {
                if (function == 16)
                    timer->start(readDeadlineMs);
                if (bytes.mid(8, 4) != request.mid(8, 4) ||
                    !send(function == 16 ? wholeRead : oldRead))
                    fail();
                return;
            }
            if (whole) {
                if (bytes.at(8) != 18) { fail(); return; }
                Batch info{};
                for (size_t i = 0; i < info.size(); ++i)
                    info[i] = word(bytes, 9 + 2 * static_cast<int>(i));
                if (!valid(info) || (writing && info != values)) { fail(); return; }
                position->setCurrentIndex(info[0] == 'A' ? 1 : 2);
                for (size_t i = 0; i < fields.size(); ++i)
                    fields[i]->setValue(info[offsets[i]]);
                finish(writing ? tr("整组配置已保存并读回确认，重启后生效。")
                               : tr("已读取整组配置，这是保存值。"), 3);
                return;
            }
            const quint16 schema = word(bytes, 9), configured = word(bytes, 11), active = word(bytes, 13);
            const auto validNode = [](quint16 n) { return n == 0 || n == 'A' || n == 'B'; };
            if (bytes.at(8) != 6 || (schema != 1 && schema != 2) || !validNode(configured) ||
                !validNode(active) || (writing && (schema != 2 || configured != (command == 0 ? 'A' : command)))) {
                fail(); return;
            }
            if (configured != 0)
                position->setCurrentIndex(configured == 'A' ? 1 : 2);
            const auto label = [](quint16 node) { return node == 0 ? QStringLiteral("?") : QString(QChar(node)); };
            QString message = tr("设备配置：%1\n当前生效：%2").arg(label(configured), label(active));
            if (writing) message.prepend(tr("已保存并读回确认。\n"));
            if (configured && active && configured != active) message += tr("\n重启后生效。");
            finish(message, schema);
        });
        // Use the normal connection deadline. Only a sent FC16 is given more
        // time to complete FlashDB work; never retry either write automatically.
        timer->start(readDeadlineMs);
        sock->connectToHost(address, port);
    };
    connect(read, &QPushButton::clicked, this, [=] { transact(-1, {}); });
    connect(write, &QPushButton::clicked, this, [=] {
        if (*mode < 2 || position->currentIndex() == 0) return;
        Batch values{static_cast<quint16>(position->currentIndex() == 1 ? 'A' : 'B')};
        if (*mode == 3) {
            for (size_t i = 0; i < fields.size(); ++i)
                values[offsets[i]] = static_cast<quint16>(fields[i]->value());
            if (!valid(values)) {
                QMessageBox::warning(this, tr("配置无效"), tr("二级温度阈值必须高于一级。"));
                return;
            }
        }
        transact(values[0], values);
    });
    connect(restore, &QPushButton::clicked, this, [=] {
        if (*mode < 2) return;
        const auto scope = *mode == 3 ? tr("将整组配置恢复为默认值？") : tr("将业务位置恢复为默认值？");
        if (QMessageBox::question(this, tr("恢复默认"), scope, QMessageBox::Yes | QMessageBox::Cancel,
                                  QMessageBox::Cancel) == QMessageBox::Yes)
            transact(0, DeviceConfigDraft::Defaults);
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
    connect(load, &QPushButton::clicked, this, [=] {
        if (!read->isEnabled()) return;
        const QString path = QFileDialog::getOpenFileName(this, tr("载入本机配置草稿"), {},
                                                        tr("Widetemp 草稿 (*.wdcfg.json)"));
        if (path.isEmpty())
            return;
        QString fullError, oldError;
        Batch nextFull{};
        DeviceConfigDraft::Position next{};
        if (DeviceConfigDraft::loadFull(path, nextFull, fullError)) {
            const bool incompatible = *mode == 1 || *mode == 2;
            if (incompatible) {
                *mode = 0;
                write->setEnabled(false);
                restore->setEnabled(false);
            }
            *showingFull = true;
            full->show();
            full->setEnabled(true);
            position->setCurrentIndex(nextFull[0] == 'A' ? 1 : 2);
            for (size_t i = 0; i < fields.size(); ++i)
                fields[i]->setValue(nextFull[offsets[i]]);
            status->setText(incompatible ? tr("已载入整组配置，当前固件不支持整组写入。")
                                         : tr("已载入整组配置，未写入设备。"));
            return;
        }
        if (!DeviceConfigDraft::load(path, next, oldError)) {
            QMessageBox::warning(this, tr("载入失败"), fullError);
            return;
        }
        position->setCurrentIndex(next == DeviceConfigDraft::Position::A ? 1 : 2);
        status->setText(tr("已载入 A/B 位，其他参数未改动，未写入设备。"));
    });
    connect(save, &QPushButton::clicked, this, [=] {
        if (!read->isEnabled() || position->currentIndex() == 0)
            return;
        QFileDialog dialog(this, tr("保存本机配置草稿"), {}, tr("Widetemp 草稿 (*.wdcfg.json)"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(QStringLiteral("wdcfg.json"));
        if (dialog.exec() != QDialog::Accepted)
            return;
        QString error;
        const auto value = position->currentIndex() == 1 ? DeviceConfigDraft::Position::A
                                                         : DeviceConfigDraft::Position::B;
        const auto path = dialog.selectedFiles().constFirst();
        Batch values{static_cast<quint16>(value == DeviceConfigDraft::Position::A ? 'A' : 'B')};
        if (*showingFull)
            for (size_t i = 0; i < fields.size(); ++i)
                values[offsets[i]] = static_cast<quint16>(fields[i]->value());
        const bool ok = *showingFull ? DeviceConfigDraft::saveFull(path, values, error)
                                     : DeviceConfigDraft::save(path, value, error);
        if (!ok) {
            QMessageBox::warning(this, tr("保存失败"), error);
            return;
        }
        status->setText(tr("已保存本机草稿，未写入设备。"));
    });
}
