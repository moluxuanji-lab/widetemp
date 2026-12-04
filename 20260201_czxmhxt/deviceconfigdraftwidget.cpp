// SPDX-License-Identifier: GPL-3.0-or-later
#include "deviceconfigdraftwidget.h"
#include "deviceconfigdraft.h"

#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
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
    auto *notice = new QLabel(tr("本机草稿不会自动下发。设备按钮只读取快照，不写入、不恢复默认、不重启。读取前请先断开运行时间页的连接。"), device);
    notice->setWordWrap(true);
    deviceLayout->addWidget(notice);
    auto *read = new QPushButton(tr("读取设备"), device);
    read->setObjectName(QStringLiteral("configReadDevice"));
    deviceLayout->addWidget(read);
    auto *snapshot = new QLabel(tr("尚未读取设备"), device);
    snapshot->setObjectName(QStringLiteral("configDeviceSnapshot"));
    snapshot->setWordWrap(true);
    deviceLayout->addWidget(snapshot);
    for (const auto &label : {tr("写入设备"), tr("恢复设备默认")}) {
        auto *button = new QPushButton(label, device);
        button->setEnabled(false);
        deviceLayout->addWidget(button);
    }
    layout->addWidget(device);

    connect(read, &QPushButton::clicked, this, [this, read, snapshot, address, port] {
        auto *socket = new QTcpSocket(this);
        auto *deadline = new QTimer(socket);
        deadline->setSingleShot(true);
        socket->setReadBufferSize(16);
        const auto id = static_cast<quint16>(QRandomGenerator::global()->generate());
        read->setEnabled(false);
        snapshot->setText(tr("正在读取设备快照…"));

        const auto finish = [this, read, snapshot, socket, deadline](const QString &text) {
            deadline->stop();
            socket->disconnect(this);
            socket->abort();
            socket->deleteLater();
            read->setEnabled(true);
            snapshot->setText(text);
        };

        connect(deadline, &QTimer::timeout, this, [this, finish] {
            finish(tr("设备读取超时。请确认已断开运行时间页，且固件支持配置读取。"));
        });
        connect(socket, &QTcpSocket::connected, this, [this, socket, id, finish] {
            auto request = QByteArray::fromHex("000000000006010301000003");
            request[0] = static_cast<char>(id >> 8);
            request[1] = static_cast<char>(id);
            if (socket->write(request) != request.size())
                finish(tr("发送只读请求失败。"));
        });
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        connect(socket, &QTcpSocket::errorOccurred, this, [this, finish](QAbstractSocket::SocketError) {
#else
        connect(socket, QOverload<QAbstractSocket::SocketError>::of(&QTcpSocket::error), this,
                [this, finish](QAbstractSocket::SocketError) {
#endif
            finish(tr("设备不可读。请检查维护链路，确认已断开运行时间页。"));
        });
        connect(socket, &QTcpSocket::readyRead, this,
                [this, socket, id, finish, bytes = QByteArray{}]() mutable {
            bytes += socket->read(16 - bytes.size());
            if (bytes.size() < 7)
                return;
            const auto length = word(bytes, 4);
            if (word(bytes, 0) != id || word(bytes, 2) != 0 || bytes.at(6) != 1 ||
                (length != 3 && length != 9) || bytes.size() > 6 + length) {
                finish(tr("设备响应无效。"));
                return;
            }
            if (bytes.size() < 6 + length)
                return;
            if (length == 3 && static_cast<quint8>(bytes.at(7)) == 0x83 && bytes.at(8) == 2) {
                finish(tr("此固件不支持读取配置快照。"));
                return;
            }
            if (length != 9 || bytes.at(7) != 3 || bytes.at(8) != 6 || word(bytes, 9) != 1) {
                finish(tr("设备返回的配置格式不受支持。"));
                return;
            }
            const auto configured = word(bytes, 11);
            const auto active = word(bytes, 13);
            const auto valid = [](quint16 value) { return value == 0 || value == 'A' || value == 'B'; };
            if (!valid(configured) || !valid(active)) {
                finish(tr("设备返回的 A/B 位置无效。"));
                return;
            }
            const auto label = [this](quint16 value) {
                return value == 0 ? tr("未报告") : QString(QChar(value));
            };
            QString result = tr("设备参数 A/B 位：%1（未验证持久化）\n启动时已应用 A/B 位：%2")
                             .arg(label(configured), label(active));
            if (configured != 0 && active != 0 && configured != active)
                result += tr("\n配置与生效值不同，请按维护流程确认后再重启。");
            finish(result);
        });
        deadline->start(3000);
        socket->connectToHost(address, port);
    });

    auto *local = new QGroupBox(tr("本机配置草稿"), this);
    auto *localLayout = new QFormLayout(local);
    auto *position = new QComboBox(local);
    position->addItems({tr("未选择"), QStringLiteral("A"), QStringLiteral("B")});
    localLayout->addRow(tr("业务以太网位置"), position);
    auto *load = new QPushButton(tr("载入本机文件"), local);
    auto *save = new QPushButton(tr("保存本机文件"), local);
    save->setEnabled(false);
    localLayout->addRow(load, save);
    auto *status = new QLabel(tr("本机草稿与设备当前配置无关。"), local);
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
