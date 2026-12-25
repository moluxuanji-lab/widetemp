// SPDX-License-Identifier: GPL-3.0-or-later
#include "deviceconfigdraftwidget.h"
#include "deviceconfigdraft.h"
#include "dialoghelper.h"
#include "fluentui.h"

#include <QByteArray>
#include <QCoreApplication>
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
#include <optional>

namespace {
constexpr quint16 ConfigStartRegister = 0x0110;
constexpr quint16 ConfigRegisterCount = 9;
constexpr int ConfigPayloadBytes = 2 * ConfigRegisterCount;

void appendWord(QByteArray &bytes, quint16 value)
{
    bytes.append(static_cast<char>(value >> 8));
    bytes.append(static_cast<char>(value));
}

QByteArray configRequest(bool writing)
{
    QByteArray request = QByteArray::fromHex("00000000");
    appendWord(request, writing ? 7 + ConfigPayloadBytes : 6);
    request.append(static_cast<char>(1)); // Unit ID
    request.append(writing ? char(16) : char(3));
    appendWord(request, ConfigStartRegister);
    appendWord(request, ConfigRegisterCount);
    if (writing)
        request.append(static_cast<char>(ConfigPayloadBytes));
    return request;
}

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
    layout->setContentsMargins(24,20,24,24);
    layout->setSpacing(12);
    layout->addWidget(FluentUI::title(tr("设备配置"),"page",this));
    auto *device = new QGroupBox(tr("设备"), this);
    auto *deviceLayout = new QVBoxLayout(device);
    const auto guidance = tr("配置写入仅支持维护口。操作前请先在“Modbus 维护”页断开连接。");
    auto *notice = new QLabel(guidance, device);
    notice->setObjectName(QStringLiteral("configMaintenanceNotice"));
    const auto showBusy = [notice] {
        notice->setText(tr("维护口正忙，本次操作未发送。请先在“Modbus 维护”页断开连接，或等待其他配置操作完成。"));
    };
    notice->setWordWrap(true);
    deviceLayout->addWidget(notice);
    auto *full = new QWidget(device);
    auto *fullLayout = new QFormLayout(full);
    /* 业务以太网位置（offset 0）与电池柜编号（offset 7）已随 6A 退役，不再展示；
     * 读取、载入和写入时保留其实际值，避免在只读界面中静默改写设备隐藏字段。 */
    const std::array<QString, 6> names{tr("烟雾阈值"), tr("一级温度阈值"), tr("二级温度阈值"),
        tr("探测器屏蔽位图"), tr("BMS 屏蔽"), tr("亮度")};
    const std::array<int, 6> lo{1, 1, 1, 0, 0, 0}, hi{520, 200, 200, 255, 1, 100};
    const std::array<int, 6> offsets{1, 2, 3, 5, 6, 8};
    std::array<QSpinBox *, 6> fields{};
    for (size_t i = 0; i < fields.size(); ++i) {
        fields[i] = new QSpinBox(full);
        fields[i]->setRange(lo[i], hi[i]);
        fields[i]->setMaximumWidth(160);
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

    auto *local = new QGroupBox(tr("配置文件"), this);
    auto *localLayout = new QFormLayout(local);
    auto *load = new QPushButton(tr("载入"), local);
    auto *save = new QPushButton(tr("保存"), local);
    load->setObjectName(QStringLiteral("configLoadDraft"));
    save->setObjectName(QStringLiteral("configSaveDraft"));
    save->setEnabled(false);
    auto *fileActions = new QHBoxLayout;
    fileActions->setSpacing(8);
    for (auto *button : {load, save}) {
        button->setMinimumSize(104, 32);
        button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        fileActions->addWidget(button);
    }
    fileActions->addStretch();
    localLayout->addRow(fileActions);
    auto *status = new QLabel(tr("载入文件不会写入设备。"), local);
    status->setWordWrap(true);
    localLayout->addRow(status);
    layout->addWidget(local);
    layout->addStretch();

    using Batch = DeviceConfigDraft::FullConfig;
    const auto valid = DeviceConfigDraft::validFull;
    auto verifiedTarget = std::make_shared<QHostAddress>();
    auto loadingValues = std::make_shared<bool>(false);
    auto lastDeviceValues = std::make_shared<std::optional<Batch>>();
    auto draftDirty = std::make_shared<bool>(false);
    auto hiddenBase = std::make_shared<Batch>(DeviceConfigDraft::Defaults);
    const auto syncSave = [=] {
        save->setEnabled(read->isEnabled() && !full->isHidden());
    };
    const auto currentValues = [=] {
        Batch values = *hiddenBase;
        for (size_t i = 0; i < fields.size(); ++i)
            values[offsets[i]] = static_cast<quint16>(fields[i]->value());
        return values;
    };
    auto transact = [=](bool writing, Batch values) {
        const auto target = address.isNull() ? WidetempMaintenance::savedAddress() : address;
        if (writing && *verifiedTarget != target) {
            *verifiedTarget = QHostAddress{};
            write->setEnabled(false);
            restore->setEnabled(false);
            snapshot->setText(tr("维护目标 IP 已更改。请先读取新设备，再写入配置。"));
            return;
        }
        if (!m_session.tryAcquire(target, port)) {
            showBusy();
            return;
        }
        notice->setText(guidance);
        constexpr int readDeadlineMs = 3000;
        constexpr int wholeWriteDeadlineMs = 60000;
        *verifiedTarget = QHostAddress{};
        auto *sock = new QTcpSocket(this);
        auto *timer = new QTimer(sock);
        timer->setSingleShot(true);
        sock->setReadBufferSize(32);
        for (auto *button : {read, write, restore})
            button->setEnabled(false);
        full->setEnabled(false);
        save->setEnabled(false);
        snapshot->setText(writing ? tr("正在保存整组配置，等待设备确认。")
                                  : tr("正在读取设备…"));
        struct TxnState { bool networkClosed = false; bool finished = false; };
        auto txn = std::make_shared<TxnState>();
        const auto detachNetwork = [=] {
            if (txn->networkClosed)
                return;
            txn->networkClosed = true;
            QObject::disconnect(timer, nullptr, this, nullptr);
            QObject::disconnect(sock, nullptr, this, nullptr);
            timer->stop();
            sock->abort();
            m_session.release();
        };
        const auto finish = [=](const QString &message, bool supported = false) {
            if (txn->finished)
                return;
            txn->finished = true;
            detachNetwork();
            // Delete only after any modal overwrite prompt has closed: the
            // socket signal handler that owns this transaction is still on the
            // stack, and a nested modal loop must never delete it underneath.
            sock->deleteLater();
            *verifiedTarget = supported ? target : QHostAddress{};
            if (!supported)
                lastDeviceValues->reset();
            full->setVisible(supported);
            full->setEnabled(supported);
            read->setEnabled(true);
            write->setEnabled(supported);
            restore->setEnabled(supported);
            syncSave();
            snapshot->setText(message);
        };
        const auto fail = [=] {
            if (txn->finished)
                return;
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
        const auto wholeRead = configRequest(false);
        connect(sock, &QTcpSocket::connected, this, [=] {
            if (txn->networkClosed || txn->finished)
                return;
            auto request = wholeRead;
            if (writing) {
                request = configRequest(true);
                for (quint16 value : values)
                    appendWord(request, value);
            }
            if (!send(request))
                fail();
            else if (writing)
                timer->start(wholeWriteDeadlineMs);
        });
        connect(timer, &QTimer::timeout, this, [=] {
            if (txn->networkClosed || txn->finished)
                return;
            fail();
        });
        connect(sock, &QTcpSocket::errorOccurred, this, [=](QAbstractSocket::SocketError) {
            if (txn->networkClosed || txn->finished)
                return;
            fail();
        });
        connect(sock, &QTcpSocket::readyRead, this, [=] {
            if (txn->networkClosed || txn->finished)
                return;
            frame->received += sock->read(32 - frame->received.size());
            const QByteArray &bytes = frame->received, &request = frame->request;
            if (bytes.size() < 7 || request.size() < 12)
                return;
            const auto length = word(bytes, 4);
            const auto function = static_cast<quint8>(request.at(7));
            const auto expected = function == 3 ? 3 + ConfigPayloadBytes : 6;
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
                if (!writing && bytes.at(8) == 2)
                    finish(tr("此固件不支持整组配置。"));
                else if (!writing && bytes.at(8) == 3)
                    finish(tr("设备原有配置缺失或无效。请先核对设备配置，禁止写入。"));
                else if (bytes.at(8) == 6) {
                    if (!writing)
                        finish(tr("设备忙，请稍后重新读取。"));
                    else if (function == 3)
                        finish(tr("设备已应答写入，但读回时设备忙。请稍后重新读取，勿直接重写。"));
                    else
                        finish(tr("设备忙，请读取后再操作。"));
                } else if (writing && function != 3)
                    finish(tr("设备拒绝写入或未能确认持久化，请重新读取。"));
                else
                    fail();
                return;
            }
            if (response != function) { fail(); return; }
            if (function == 16) {
                timer->start(readDeadlineMs);
                if (bytes.mid(8, 4) != request.mid(8, 4) || !send(wholeRead))
                    fail();
                return;
            }
            if (bytes.at(8) != ConfigPayloadBytes) { fail(); return; }
            Batch info{};
            for (size_t i = 0; i < info.size(); ++i)
                info[i] = word(bytes, 9 + 2 * static_cast<int>(i));
            if (!valid(info) || (writing && info != values)) { fail(); return; }
            // The network exchange is complete. Stop the read deadline and detach
            // socket callbacks before any modal confirmation can run a nested loop.
            detachNetwork();
            *lastDeviceValues = info;
            bool overwriteFields = true;
            if (!writing && *draftDirty && info != currentValues()) {
                overwriteFields = UiDialogs::confirm(
                    this,
                    tr("覆盖当前草稿？"),
                    tr("已读取设备当前配置，但编辑区存在尚未写入的草稿。\n是否用设备当前值覆盖编辑区？"),
                    tr("覆盖为设备值"),
                    tr("保留草稿"),
                    QMessageBox::Question);
            }
            if (overwriteFields) {
                *hiddenBase = info;
                *loadingValues = true;
                for (size_t i = 0; i < fields.size(); ++i)
                    fields[i]->setValue(info[offsets[i]]);
                *loadingValues = false;
                *draftDirty = false;
            }
            finish(writing ? tr("整组配置已保存并读回确认。")
                           : (overwriteFields
                                  ? tr("已读取当前整组配置，尚未验证是否已保存。")
                                  : tr("已读取设备配置并保留当前草稿，尚未写入设备。")),
                   true);
        });
        // Use the normal connection deadline. Only a sent FC16 is given more
        // time to complete FlashDB work; never retry a write automatically.
        timer->start(readDeadlineMs);
        sock->connectToHost(target, port);
    };
    connect(read, &QPushButton::clicked, this, [=] { transact(false, {}); });
    connect(write, &QPushButton::clicked, this, [=] {
        if (verifiedTarget->isNull()) return;
        const auto target = address.isNull() ? WidetempMaintenance::savedAddress() : address;
        if (target != *verifiedTarget) {
            *verifiedTarget = QHostAddress{};
            write->setEnabled(false);
            restore->setEnabled(false);
            snapshot->setText(tr("维护目标 IP 已更改。请先读取新设备，再写入配置。"));
            return;
        }
        const auto values = currentValues();
        if (!valid(values)) {
            UiDialogs::warning(this, tr("配置无效"), tr("二级温度阈值必须高于一级。"));
            return;
        }
        if (ModbusSession::busy(target, port)) {
            showBusy();
            return;
        }
        QStringList changes;
        if (lastDeviceValues->has_value()) {
            const Batch &oldValues = **lastDeviceValues;
            for (size_t i = 0; i < fields.size(); ++i) {
                const quint16 oldVal = oldValues[offsets[i]];
                const quint16 newVal = values[offsets[i]];
                if (oldVal != newVal)
                    changes.append(tr("%1：%2 → %3").arg(names[i]).arg(oldVal).arg(newVal));
            }
            if (oldValues[0] != values[0]) {
                changes.append(tr("业务以太网位置（隐藏）：%1 → %2")
                                   .arg(QChar(oldValues[0])).arg(QChar(values[0])));
            }
            if (oldValues[7] != values[7]) {
                changes.append(tr("电池柜编号（隐藏）：%1 → %2")
                                   .arg(oldValues[7]).arg(values[7]));
            }
        }
        QString prompt = changes.isEmpty()
            ? tr("当前编辑值与设备读回值一致，确认重新写入整组配置？")
            : tr("即将写入以下变更：\n%1").arg(changes.join(QLatin1Char('\n')));
        prompt += tr("\n\n说明：保存并读回确认后立即生效；阈值和屏蔽会立即参与火警判定，亮度立即应用，并持久保存、重启后保留。");
        if (UiDialogs::confirm(this, tr("确认写入设备配置"), prompt,
                               tr("确认写入"), tr("取消"), QMessageBox::Warning)) {
            transact(true, values);
        }
    });
    connect(restore, &QPushButton::clicked, this, [=] {
        if (verifiedTarget->isNull()) return;
        const auto target = address.isNull() ? WidetempMaintenance::savedAddress() : address;
        if (ModbusSession::busy(target, port)) {
            showBusy();
            return;
        }
        if (UiDialogs::confirm(
                this, tr("恢复默认"),
                tr("将整组配置恢复为默认值（包括隐藏的业务以太网位置、电池柜编号）？\n\n"
                   "恢复后会立即生效：阈值和屏蔽立即参与火警判定，亮度立即应用，并持久保存、重启后保留；"
                   "隐藏字段也会恢复为默认值。"),
                tr("恢复默认"), tr("取消"), QMessageBox::Question)) {
            transact(true, DeviceConfigDraft::Defaults);
        }
    });

    for (auto *field : fields) {
        connect(field, qOverload<int>(&QSpinBox::valueChanged), this, [loadingValues, draftDirty, status](int) {
            if (!*loadingValues) {
                *draftDirty = true;
                status->setText(tr("本机草稿未保存。"));
            }
        });
    }
    connect(load, &QPushButton::clicked, this, [=] {
        if (!read->isEnabled()) return;
        QFileDialog::Options dialogOptions = QFileDialog::Options();
        if (QCoreApplication::instance() &&
            QCoreApplication::instance()->testAttribute(Qt::AA_DontUseNativeDialogs))
            dialogOptions |= QFileDialog::DontUseNativeDialog;
        const QString path = QFileDialog::getOpenFileName(this, tr("载入本机配置草稿"), {},
                                                        tr("Widetemp 草稿 (*.wdcfg.json)"),
                                                        nullptr, dialogOptions);
        if (path.isEmpty())
            return;
        QString error;
        Batch values{};
        if (!DeviceConfigDraft::loadFull(path, values, error)) {
            UiDialogs::warning(this, tr("载入失败"), error);
            return;
        }
        full->show();
        full->setEnabled(true);
        (*hiddenBase)[0] = values[0];
        (*hiddenBase)[7] = values[7];
        *loadingValues = true;
        for (size_t i = 0; i < fields.size(); ++i)
            fields[i]->setValue(values[offsets[i]]);
        *loadingValues = false;
        *draftDirty = true;
        syncSave();
        status->setText(tr("已载入整组配置，未写入设备。"));
    });
    connect(save, &QPushButton::clicked, this, [=] {
        if (!read->isEnabled() || full->isHidden())
            return;
        QFileDialog dialog(this, tr("保存本机配置草稿"), {}, tr("Widetemp 草稿 (*.wdcfg.json)"));
        if (QCoreApplication::instance() &&
            QCoreApplication::instance()->testAttribute(Qt::AA_DontUseNativeDialogs))
            dialog.setOption(QFileDialog::DontUseNativeDialog, true);
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(QStringLiteral("wdcfg.json"));
        if (dialog.exec() != QDialog::Accepted)
            return;
        QString error;
        if (!DeviceConfigDraft::saveFull(dialog.selectedFiles().constFirst(), currentValues(), error)) {
            UiDialogs::warning(this, tr("保存失败"), error);
            return;
        }
        *draftDirty = false;
        status->setText(tr("已保存本机草稿，未写入设备。"));
    });
}
