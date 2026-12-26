// SPDX-License-Identifier: GPL-3.0-or-later
#include "deviceconfigdraftwidget.h"
#include "deviceconfigdraft.h"
#include "dialoghelper.h"
#include "fluentui.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>
#include "modbussession.h"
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

DeviceConfigDraftWidget::DeviceConfigDraftWidget(ModbusMonitor &connection, QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    setObjectName(QStringLiteral("maintenanceConfigSection"));
    layout->setContentsMargins(0,0,0,0);
    auto *deviceLayout = FluentUI::card(tr("设备配置"), this);
    auto *device = deviceLayout->parentWidget();
    layout->addWidget(device);
    auto *full = new QWidget(device);
    auto *columns = new QBoxLayout(QBoxLayout::TopToBottom, full);
    columns->setContentsMargins(0,0,0,0);
    columns->setSpacing(12);
    std::array<QFormLayout *,2> forms{new QFormLayout, new QFormLayout};
    for (auto *form : forms) {
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        form->setVerticalSpacing(8);
        columns->addLayout(form,1);
    }
    /* 业务以太网位置（offset 0）与电池柜编号（offset 7）已随 6A 退役，不再展示；
     * 读取、载入和写入时保留其实际值，避免在只读界面中静默改写设备隐藏字段。 */
    const std::array<QString, 6> names{tr("烟雾阈值"), tr("一级温度阈值"), tr("二级温度阈值"),
        tr("探测器屏蔽位图"), tr("BMS 屏蔽"), tr("亮度")};
    const std::array<int, 6> lo{1, 1, 1, 0, 0, 0}, hi{520, 200, 200, 255, 1, 100};
    const std::array<int, 6> offsets{1, 2, 3, 5, 6, 8};
    const std::array<QString, 6> prefixes{
        QStringLiteral("configSmoke"), QStringLiteral("configTempWarn"),
        QStringLiteral("configTempAlarm"), QStringLiteral("configDetectorMask"),
        QStringLiteral("configBmsMask"), QStringLiteral("configBrightness")};
    std::array<QSpinBox *, 6> fields{};
    for (size_t i = 0; i < fields.size(); ++i) {
        fields[i] = new QSpinBox(full);
        fields[i]->setRange(lo[i], hi[i]);
        fields[i]->setObjectName(QStringLiteral("configField%1").arg(static_cast<int>(i)));
        auto *box = FluentUI::numberBox(
            fields[i], tr("减小%1").arg(names[i]), tr("增大%1").arg(names[i]), prefixes[i]);
        box->focusProxy()->setAccessibleName(names[i]);
        box->setMaximumWidth(160);
        FluentUI::addFormRow(forms[i / 3], names[i], box)->setBuddy(box->focusProxy());
    }
    full->hide();

    auto *buttons = new QHBoxLayout;
    auto *read = new QPushButton(tr("读取"), device);
    auto *write = new QPushButton(tr("写入"), device);
    auto *restore = new QPushButton(tr("恢复默认"), device);
    read->setObjectName(QStringLiteral("configReadDevice"));
    write->setObjectName(QStringLiteral("configWriteDevice"));
    restore->setObjectName(QStringLiteral("configRestoreDevice"));
    for (auto *button : {read, write, restore}) {
        button->setMinimumHeight(32);
        buttons->addWidget(button);
    }
    buttons->addStretch();
    write->setEnabled(false);
    restore->setEnabled(false);
    auto *actions = new QBoxLayout(QBoxLayout::TopToBottom);
    actions->setSpacing(12);
    auto *commands = new QVBoxLayout;
    commands->addLayout(buttons);
    actions->addLayout(commands,3);
    auto *snapshot = new QLabel(tr("尚未读取设备"), device);
    snapshot->setObjectName(QStringLiteral("configDeviceSnapshot"));
    snapshot->setWordWrap(true);
    commands->addWidget(snapshot);
    auto *draft = new QVBoxLayout;
    auto *load = new QPushButton(tr("载入草稿"), device);
    auto *save = new QPushButton(tr("保存草稿"), device);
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
    draft->addLayout(fileActions);
    auto *status = new QLabel(tr("仅保存在本机，不写入设备。"), device);
    status->setWordWrap(true);
    draft->addWidget(status);
    actions->addLayout(draft,2);
    deviceLayout->addLayout(actions);
    deviceLayout->addWidget(full);
    new FluentUI::ResizeObserver(this, [this, actions, columns] {
        const auto direction = width() >= 720 ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
        actions->setDirection(direction);
        columns->setDirection(direction);
    });

    using Batch = DeviceConfigDraft::FullConfig;
    const auto valid = DeviceConfigDraft::validFull;
    auto *monitor = &connection;
    auto loadingValues = std::make_shared<bool>(false);
    auto lastDeviceValues = std::make_shared<std::optional<Batch>>();
    auto draftDirty = std::make_shared<bool>(false);
    auto hiddenBase = std::make_shared<Batch>(DeviceConfigDraft::Defaults);
    syncControls = [=] {
        read->setEnabled(m_connected && !m_busy);
        write->setEnabled(m_connected && m_verified && !m_busy);
        restore->setEnabled(write->isEnabled());
        load->setEnabled(!m_busy);
        save->setEnabled(!m_busy && !full->isHidden());
    };
    syncControls();
    const auto currentValues = [=] {
        Batch values = *hiddenBase;
        for (size_t i = 0; i < fields.size(); ++i)
            values[offsets[i]] = static_cast<quint16>(fields[i]->value());
        return values;
    };
    const auto showBusy = [snapshot] {
        snapshot->setText(tr("维护连接正在建立或执行其他操作，请稍后重试。"));
    };
    auto transact = [=](bool writing, Batch values) {
        if (!m_connected || m_busy || (writing && !m_verified)) return;
        if (!monitor->canConfigure()) {
            showBusy();
            return;
        }
        constexpr int readDeadlineMs = 3000;
        constexpr int wholeWriteDeadlineMs = 60000;
        const auto epoch = m_epoch;
        m_busy = true;
        m_verified = false;
        syncControls();
        auto *timer = new QTimer(this);
        auto *sock = monitor->configSocket();
        timer->setSingleShot(true);
        full->setEnabled(false);
        save->setEnabled(false);
        snapshot->setText(writing ? tr("正在写入，等待设备确认…")
                                  : tr("正在读取设备…"));
        struct TxnState {
            bool networkClosed = false;
            bool finished = false;
            bool synchronized = false;
            bool submitted = false;
        };
        auto txn = std::make_shared<TxnState>();
        const auto detachNetwork = [=] {
            if (txn->networkClosed)
                return;
            txn->networkClosed = true;
            QObject::disconnect(timer, nullptr, this, nullptr);
            timer->stop();
            monitor->finishConfig(txn->synchronized);
        };
        const auto finish = [=](const QString &message, bool supported = false) {
            if (txn->finished)
                return;
            txn->finished = true;
            detachNetwork();
            // Delete only after any modal overwrite prompt has closed: the
            // socket signal handler that owns this transaction is still on the
            // stack, and a nested modal loop must never delete it underneath.
            timer->deleteLater();
            m_busy = false;
            m_verified = supported && m_connected && epoch == m_epoch;
            if (!supported)
                lastDeviceValues->reset();
            full->setVisible(supported);
            full->setEnabled(supported);
            syncControls();
            snapshot->setText(supported && !m_verified
                ? tr("连接已变更，请重新读取设备。") : message);
        };
        const auto fail = [=] {
            if (txn->finished)
                return;
            if (!writing)
                finish(tr("读取失败，请检查维护连接后重试。"));
            else if (!txn->submitted)
                finish(tr("连接中断，未发送写入请求。请重新读取设备。"));
            else
                finish(tr("写入结果未知，设备可能已保存。请先读取设备，勿直接重写。"));
        };
        struct Frame { QByteArray request, received; };
        auto frame = std::make_shared<Frame>();
        auto send = [=](QByteArray request) {
            const quint16 tid=monitor->nextTransaction();
            request[0] = static_cast<char>(tid >> 8);
            request[1] = static_cast<char>(tid);
            txn->synchronized=false;
            txn->submitted=true;
            frame->request = request;
            frame->received.clear();
            return sock->write(request) == request.size();
        };
        const auto wholeRead = configRequest(false);
        const auto begin = [=] {
            if (txn->networkClosed || txn->finished)
                return;
            if (!m_connected || epoch != m_epoch) {
                txn->synchronized=true;
                finish(tr("维护目标 IP 已变更，请重新读取设备。"));
                return;
            }
            timer->start(readDeadlineMs);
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
        };
        connect(timer, &QTimer::timeout, this, [=] {
            if (txn->networkClosed || txn->finished)
                return;
            fail();
        });
        const auto receive = [=] {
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
                txn->synchronized=true;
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
            txn->synchronized=true;
            Batch info{};
            for (size_t i = 0; i < info.size(); ++i)
                info[i] = word(bytes, 9 + 2 * static_cast<int>(i));
            if (!valid(info) || (writing && info != values)) { fail(); return; }
            // The network exchange is complete. Stop the read deadline and detach
            // socket callbacks before any modal confirmation can run a nested loop.
            detachNetwork();
            // Leave readyRead before showing a modal dialog so polling replies
            // can be delivered while the user reviews the draft.
            QTimer::singleShot(0, this, [=] {
                *lastDeviceValues = info;
                bool overwriteFields = true;
                if (!writing && *draftDirty && info != currentValues()) {
                    overwriteFields = UiDialogs::confirm(
                        this,
                        tr("覆盖当前草稿？"),
                        tr("当前草稿尚未写入。\n用设备当前值覆盖编辑区？"),
                        tr("用设备值覆盖"),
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
                                      : tr("已读取设备值，保留当前草稿；未写入设备。")),
                       true);
            });
        };
        monitor->submitConfig(timer, {begin, receive, fail});
    };
    connect(read, &QPushButton::clicked, this, [=] { transact(false, {}); });
    connect(write, &QPushButton::clicked, this, [=] {
        if (!m_verified) return;
        const auto values = currentValues();
        if (!valid(values)) {
            UiDialogs::warning(this, tr("配置无效"), tr("二级温度阈值必须高于一级。"));
            return;
        }
        if (!monitor->canConfigure()) {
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
            ? tr("与设备读回值一致。仍要重写整组配置？")
            : tr("即将写入：\n%1").arg(changes.join(QLatin1Char('\n')));
        prompt += tr("\n\n读回确认后立即生效，重启后保留。阈值和屏蔽参与火警判定，亮度立即应用。");
        if (UiDialogs::confirm(this, tr("确认写入设备配置"), prompt,
                               tr("确认写入"), tr("取消"), QMessageBox::Warning)) {
            transact(true, values);
        }
    });
    connect(restore, &QPushButton::clicked, this, [=] {
        if (!m_verified) return;
        if (!monitor->canConfigure()) {
            showBusy();
            return;
        }
        if (UiDialogs::confirm(
                this, tr("恢复默认"),
                tr("恢复整组默认值，包括隐藏的业务以太网位置和电池柜编号。\n\n"
                   "立即生效，重启后保留。阈值和屏蔽参与火警判定，亮度立即应用。"),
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
        if (m_busy) return;
        QFileDialog::Options dialogOptions = QFileDialog::Options();
        if (QCoreApplication::instance() &&
            QCoreApplication::instance()->testAttribute(Qt::AA_DontUseNativeDialogs))
            dialogOptions |= QFileDialog::DontUseNativeDialog | QFileDialog::DontUseCustomDirectoryIcons;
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
        syncControls();
        status->setText(tr("已载入本机草稿，未写入设备。"));
    });
    connect(save, &QPushButton::clicked, this, [=] {
        if (m_busy || full->isHidden())
            return;
        QFileDialog dialog(this, tr("保存本机配置草稿"), {}, tr("Widetemp 草稿 (*.wdcfg.json)"));
        if (QCoreApplication::instance() &&
            QCoreApplication::instance()->testAttribute(Qt::AA_DontUseNativeDialogs)) {
            dialog.setOption(QFileDialog::DontUseNativeDialog, true);
            dialog.setOption(QFileDialog::DontUseCustomDirectoryIcons, true);
        }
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
        status->setText(tr("已保存到本机，未写入设备。"));
    });
}

void DeviceConfigDraftWidget::setConnected(bool online)
{
    if (m_connected == online) return;
    if (m_verified)
        findChild<QLabel *>("configDeviceSnapshot")->setText(tr("请重新读取设备。"));
    m_connected = online;
    ++m_epoch;
    m_verified = false;
    syncControls();
}
