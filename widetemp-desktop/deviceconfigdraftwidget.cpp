// SPDX-License-Identifier: GPL-3.0-or-later
#include "deviceconfigdraftwidget.h"
#include "deviceconfigdraft.h"
#include "dialoghelper.h"
#include "fluentui.h"
#include "localpreferences.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QVBoxLayout>
#include "modbussession.h"
#include <QTcpSocket>
#include <QTimer>
#include <QSpinBox>
#include <QSlider>
#include <QCheckBox>
#include <QSignalBlocker>
#include <QGridLayout>
#include <array>
#include <memory>
#include <optional>

namespace {
constexpr quint16 ConfigStartRegister = 0x0110;
constexpr quint16 ConfigRegisterCount = DeviceConfigDraft::FieldCount;
constexpr int ConfigPayloadBytes = 2 * ConfigRegisterCount;
constexpr int ConfigReplyMaxBytes = 9 + ConfigPayloadBytes;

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
    auto *heading = deviceLayout->itemAt(0)->widget();
    deviceLayout->removeWidget(heading);
    auto *header = new QHBoxLayout;
    header->addWidget(heading);
    header->addSpacing(4);
    deviceLayout->addLayout(header);
    auto *full = new QWidget(device);
    auto *columns = new QBoxLayout(QBoxLayout::TopToBottom, full);
    columns->setContentsMargins(0,0,0,0);
    columns->setSpacing(12);
    std::array<QFormLayout *,2> forms{new QFormLayout, new QFormLayout};
    for (size_t i = 0; i < forms.size(); ++i) {
        auto *form = forms[i];
        auto *panel = new QFrame(full);
        panel->setProperty("formGroup", true);
        auto *group = new QVBoxLayout(panel);
        group->setContentsMargins(12, 12, 12, 12);
        group->addLayout(form);
        group->addStretch();
        form->setHorizontalSpacing(16);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        form->setVerticalSpacing(8);
        columns->addWidget(panel, 1);
    }
    const std::array<QString, 6> names{tr("烟雾阈值"), tr("一级温度阈值"), tr("二级温度阈值"),
        tr("探测器屏蔽"), tr("BMS 屏蔽"), tr("亮度")};
    const std::array<int, 6> lo{1, 1, 1, 0, 0, 0}, hi{520, 200, 200, 255, 1, 100};
    const std::array<size_t, 6> offsets{
        DeviceConfigDraft::Smoke, DeviceConfigDraft::TempWarn,
        DeviceConfigDraft::TempAlarm, DeviceConfigDraft::DetectorMask,
        DeviceConfigDraft::BmsMask, DeviceConfigDraft::Brightness};
    const std::array<QString, 6> prefixes{
        QStringLiteral("configSmoke"), QStringLiteral("configTempWarn"),
        QStringLiteral("configTempAlarm"), QStringLiteral("configDetectorMask"),
        QStringLiteral("configBmsMask"), QStringLiteral("configBrightness")};
    std::array<QSpinBox *, 6> fields{};
    for (size_t i = 0; i < fields.size(); ++i) {
        fields[i] = new QSpinBox(full);
        fields[i]->setRange(lo[i], hi[i]);
        fields[i]->setObjectName(QStringLiteral("configField%1").arg(static_cast<int>(i)));
        if (offsets[i] == DeviceConfigDraft::Brightness) {
            auto *value = fields[i];
            value->hide();
            auto *row = new QWidget(full);
            row->setMaximumWidth(200);
            auto *line = new QHBoxLayout(row);
            line->setContentsMargins(0, 0, 0, 0);
            auto *slider = new QSlider(Qt::Horizontal, row);
            slider->setRange(lo[i], hi[i]);
            slider->setObjectName(prefixes[i]);
            slider->setAccessibleName(names[i]);
            auto *level = new QLabel(QString::number(value->value()), row);
            level->setMinimumWidth(level->fontMetrics().horizontalAdvance(QStringLiteral("100")));
            level->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            line->addWidget(slider, 1);
            line->addWidget(level);
            connect(slider, &QSlider::valueChanged, value, &QSpinBox::setValue);
            connect(value, &QSpinBox::valueChanged, slider, &QSlider::setValue);
            connect(value, &QSpinBox::valueChanged, level, qOverload<int>(&QLabel::setNum));
            FluentUI::addFormRow(forms[1], names[i], row)->setBuddy(slider);
            continue;
        }
        if (offsets[i] == DeviceConfigDraft::DetectorMask || offsets[i] == DeviceConfigDraft::BmsMask) {
            fields[i]->hide(); // The draft stores a bit field, the editor exposes individual addresses.
            continue;
        }
        auto *box = FluentUI::numberBox(
            fields[i], tr("减小%1").arg(names[i]), tr("增大%1").arg(names[i]), prefixes[i]);
        box->focusProxy()->setAccessibleName(names[i]);
        box->setMaximumWidth(160);
        FluentUI::addFormRow(forms[i / 3], names[i], box)->setBuddy(box->focusProxy());
    }
    auto *count = new QSpinBox(full);
    count->setObjectName(QStringLiteral("configInstalledCount"));
    count->setRange(1, DETECTOR_CAPACITY);
    count->setValue(DETECTOR_CAPACITY);
    const auto countLabel = tr("探测器数量");
    auto *countBox = FluentUI::numberBox(count, tr("减少探测器数量"), tr("增加探测器数量"),
                                         QStringLiteral("configInstalled"));
    countBox->focusProxy()->setAccessibleName(countLabel);
    countBox->setMaximumWidth(160);
    countBox->setToolTip(tr("按地址 1 至 N 轮询，保留手动屏蔽位。"));
    FluentUI::addFormRow(forms[1], countLabel, countBox)->setBuddy(countBox->focusProxy());

    auto *maskPanel = new QWidget(full);
    auto *maskGrid = new QGridLayout(maskPanel);
    maskGrid->setContentsMargins(0, 3, 0, 3);
    maskGrid->setSpacing(6);
    auto *mask = fields[3];
    for (int i = 0; i < DETECTOR_CAPACITY; ++i) {
        auto *cell = new QWidget(maskPanel);
        cell->setObjectName(QStringLiteral("maskDetectorCell%1").arg(i + 1));
        auto *cellLayout = new QVBoxLayout(cell);
        cellLayout->setContentsMargins(0, 0, 0, 0);
        cellLayout->setSpacing(2);
        auto *number = new QLabel(QString::number(i + 1).rightJustified(2, '0'), cell);
        number->setObjectName(QStringLiteral("maskDetectorLabel%1").arg(i + 1));
        number->setAlignment(Qt::AlignHCenter);
        auto *check = new QCheckBox(cell);
        check->setObjectName(QStringLiteral("maskDetector%1").arg(i + 1));
        check->setAccessibleName(tr("屏蔽探测器 %1").arg(i + 1));
        check->setFixedWidth(23);
        number->setBuddy(check);
        cellLayout->addWidget(number, 0, Qt::AlignHCenter);
        cellLayout->addWidget(check, 0, Qt::AlignHCenter);
        maskGrid->addWidget(cell, 0, i);
        const int bit = 1 << i;
        connect(check, &QCheckBox::toggled, mask, [mask, bit](bool on) {
            mask->setValue(on ? mask->value() | bit : mask->value() & ~bit);
        });
        connect(mask, &QSpinBox::valueChanged, check, [check, bit](int value) {
            const QSignalBlocker guard(check);
            check->setChecked(value & bit);
        });
        connect(count, &QSpinBox::valueChanged, cell, [cell, number, i](int n) {
            cell->setEnabled(i < n);
            const auto tip = i < n ? tr("勾选后屏蔽此探测器") : tr("未安装，保留原屏蔽设置");
            cell->setToolTip(tip);
            number->setToolTip(tip);
        });
    }
    maskGrid->setColumnStretch(DETECTOR_CAPACITY, 1);
    FluentUI::addFormRow(forms[1], tr("屏蔽探测器"), maskPanel);
    auto *bms = new QCheckBox(full);
    bms->setAccessibleName(tr("屏蔽 BMS"));
    bms->setObjectName(QStringLiteral("maskBms"));
    connect(bms, &QCheckBox::toggled, fields[4], &QSpinBox::setValue);
    connect(fields[4], &QSpinBox::valueChanged, bms, &QCheckBox::setChecked);
    FluentUI::addFormRow(forms[1], tr("屏蔽 BMS"), bms)->setBuddy(bms);

    auto *projectNameEdit = new QLineEdit(full);
    projectNameEdit->setObjectName(QStringLiteral("configProjectName"));
    projectNameEdit->setMaxLength(DeviceConfigDraft::ProjectNameMaxLen);
    projectNameEdit->setMaximumWidth(160);
    projectNameEdit->setPlaceholderText(QStringLiteral("WideTemp"));
    projectNameEdit->setAccessibleName(tr("项目名称"));
    projectNameEdit->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("^[\\x21-\\x7E]{1,15}$")), projectNameEdit));
    projectNameEdit->setToolTip(tr("1 至 15 个可见 ASCII 字符（不含空格），默认 WideTemp。"));
    projectNameEdit->setText(DeviceConfigDraft::projectName(DeviceConfigDraft::Defaults));
    FluentUI::addFormRow(forms[0], tr("项目名称"), projectNameEdit)->setBuddy(projectNameEdit);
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
    read->setProperty("primary", true);
    restore->setProperty("destructive", true);
    write->setEnabled(false);
    restore->setEnabled(false);
    buttons->setSpacing(8);
    buttons->addStretch();
    deviceLayout->addLayout(buttons);
    auto *snapshot = new QLabel(tr("尚未读取设备"), device);
    snapshot->setObjectName(QStringLiteral("configDeviceSnapshot"));
    snapshot->setWordWrap(true);
    snapshot->setProperty("tone", "muted");
    header->addWidget(snapshot, 1);
    auto *load = new QPushButton(tr("导入"), device);
    auto *save = new QPushButton(tr("导出"), device);
    load->setObjectName(QStringLiteral("configLoadDraft"));
    save->setObjectName(QStringLiteral("configSaveDraft"));
    save->setEnabled(false);
    for (auto *button : {load, save}) {
        button->setMinimumHeight(32);
        button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        header->addWidget(button);
    }

    auto *status = new QLabel(device);
    status->setWordWrap(true);
    status->hide();
    deviceLayout->addWidget(status);
    deviceLayout->addWidget(full);
    new FluentUI::ResizeObserver(this, [this, columns, maskGrid, deviceLayout] {
        const int edge = width()<320 ? 8 : 16;
        deviceLayout->setContentsMargins(edge, 12, edge, 16);
        maskGrid->setHorizontalSpacing(width()<320 ? 4 : 6);
        const auto direction = width() >= 720 ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
        columns->setDirection(direction);
    });

    using Batch = DeviceConfigDraft::FullConfig;
    const auto valid = DeviceConfigDraft::validFull;
    auto *monitor = &connection;
    auto loadingValues = std::make_shared<bool>(false);
    auto lastDeviceValues = std::make_shared<std::optional<Batch>>();
    auto draftDirty = std::make_shared<bool>(false);
    syncControls = [=] {
        read->setEnabled(m_connected && !m_busy);
        write->setEnabled(m_connected && m_verified && !m_busy);
        restore->setEnabled(write->isEnabled());
        load->setEnabled(!m_busy);
        save->setEnabled(!m_busy && !full->isHidden());
    };
    syncControls();
    const auto currentValues = [=](bool *ok = nullptr) {
        Batch values = DeviceConfigDraft::Defaults;
        for (size_t i = 0; i < fields.size(); ++i)
            values[offsets[i]] = static_cast<quint16>(fields[i]->value());
        values[DeviceConfigDraft::DetectorCount] = static_cast<quint16>(count->value());
        const bool nameOk = DeviceConfigDraft::setProjectName(values, projectNameEdit->text());
        if (ok)
            *ok = nameOk;
        return values;
    };
    const auto displayValues = [=](const Batch &values) {
        *loadingValues = true;
        for (size_t i = 0; i < fields.size(); ++i)
            fields[i]->setValue(values[offsets[i]]);
        count->setValue(values[DeviceConfigDraft::DetectorCount]);
        projectNameEdit->setText(DeviceConfigDraft::projectName(values));
        *loadingValues = false;
    };
    loadCache = [=] {
        lastDeviceValues->reset();
        const auto bytes = LocalPreferences::readValue(m_cacheKey).toByteArray();
        Batch values{};
        if (bytes.size() == ConfigPayloadBytes) {
            for (size_t i = 0; i < values.size(); ++i)
                values[i] = word(bytes, int(2 * i));
        }
        const bool available = bytes.size() == ConfigPayloadBytes && valid(values);
        m_cachedCount = available ? values[DeviceConfigDraft::DetectorCount] : 0;
        emit detectorCountChanged(m_cachedCount);
        if (!*draftDirty) {
            status->hide();
            displayValues(available ? values : DeviceConfigDraft::Defaults);
            full->setVisible(available);
            full->setEnabled(!m_busy);
            snapshot->setText(available ? QString() : tr("尚未读取设备"));
        } else {
            snapshot->setText(tr("目标已切换，保留当前草稿。"));
        }
        syncControls();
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
        status->hide();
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
            timer->deleteLater();
            m_busy = false;
            m_verified = supported && m_connected && epoch == m_epoch;
            if (!m_verified)
                lastDeviceValues->reset();
            const auto &actual = m_verified && *lastDeviceValues
                ? **lastDeviceValues : DeviceConfigDraft::Defaults;
            if (m_verified && *lastDeviceValues) {
                m_cachedCount = actual[DeviceConfigDraft::DetectorCount];
                emit detectorCountChanged(m_cachedCount);
                // Persist only the validated FC03 response, even when the user
                // elects to keep a different draft in the editor.
                QByteArray payload;
                for (const auto value : actual) appendWord(payload, value);
                if (!m_cacheKey.isEmpty() && !LocalPreferences::saveValues({{m_cacheKey, payload}})) {
                    status->setText(tr("本机配置保存失败。"));
                    status->show();
                }
            }
            emit alarmThresholdsChanged(actual[DeviceConfigDraft::TempWarn],
                                        actual[DeviceConfigDraft::TempAlarm]);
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
            frame->received += sock->read(ConfigReplyMaxBytes - frame->received.size());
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
                const auto code = bytes.at(8);
                if (!writing && code == 2)
                    finish(tr("此固件不支持整组配置。"));
                else if (!writing && code == 3)
                    finish(tr("设备原有配置缺失或无效。请先核对设备配置，禁止写入。"));
                else if (code == 4) {
                    if (!writing)
                        finish(tr("设备配置存储失败，请稍后重新读取。"));
                    else if (function == 3)
                        finish(tr("设备已应答写入，但读回时存储失败，结果尚未确认。请重新读取核对，勿直接重写。"));
                    else
                        finish(tr("设备存储失败，写入未完成。请检查设备后重新读取。"));
                } else if (code == 5) {
                    if (!writing)
                        finish(tr("设备正在处理，请稍后重新读取。"));
                    else if (function == 3)
                        finish(tr("设备已应答写入，但读回正在处理，尚未确认。请稍后重新读取，勿直接重写。"));
                    else
                        finish(tr("设备正在处理写入，结果尚未确认。请稍后重新读取，勿直接重写。"));
                } else if (code == 6) {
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
            detachNetwork();
            QTimer::singleShot(0, this, [=] {
                const auto stale = [=] {
                    if (m_connected && epoch == m_epoch)
                        return false;
                    finish(writing ? tr("原目标已写入并读回确认。连接已变更，请读取当前设备。")
                                   : tr("连接已变更，请重新读取设备。"));
                    return true;
                };
                if (stale())
                    return;
                bool overwriteFields = true;
                bool draftNameOk = false;
                const Batch draft = currentValues(&draftNameOk);
                bool differs = !draftNameOk || draft != info;
                if (!writing && *draftDirty && differs) {
                    overwriteFields = UiDialogs::confirm(
                        this,
                        tr("覆盖当前草稿"),
                        tr("当前草稿尚未写入，请确认是否用设备当前值覆盖编辑区？"),
                        tr("用设备值覆盖"),
                        tr("保留草稿"),
                        QMessageBox::Question);
                }
                if (stale())
                    return;
                *lastDeviceValues = info;
                if (overwriteFields) {
                    displayValues(info);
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
        bool nameOk = false;
        const auto values = currentValues(&nameOk);
        if (!nameOk) {
            UiDialogs::warning(this, tr("配置无效"),
                               tr("项目名称必须为 1 至 15 个可见 ASCII 字符（不含空格）。"));
            return;
        }
        if (!valid(values)) {
            UiDialogs::warning(this, tr("配置无效"), tr("二级温度阈值必须高于一级。"));
            return;
        }
        if (!monitor->canConfigure()) {
            showBusy();
            return;
        }
        if (UiDialogs::confirm(this, tr("写入设备配置"), tr("请确认是否将当前设定值写入设备？"),
                               tr("确认写入"))) {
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
                tr("请确认是否将当前设备参数恢复为默认值？"),
                tr("恢复默认"), tr("取消"), QMessageBox::Warning, {}, QMessageBox::Yes, true)) {
            auto defaults = DeviceConfigDraft::Defaults;
            if (*lastDeviceValues)
                defaults[DeviceConfigDraft::DetectorCount] =
                    (**lastDeviceValues)[DeviceConfigDraft::DetectorCount];
            transact(true, defaults);
        }
    });

    connect(count, qOverload<int>(&QSpinBox::valueChanged), this, [=](int) {
        if (!*loadingValues) {
            *draftDirty = true;
            status->setText(tr("安装数量已修改，尚未写入。请核对实际接线和勾选的屏蔽项。"));
            status->show();
        }
    });
    connect(projectNameEdit, &QLineEdit::textChanged, this, [loadingValues, draftDirty, status](const QString &) {
        if (!*loadingValues) {
            *draftDirty = true;
            status->setText(tr("配置已修改，未导出。"));
            status->show();
        }
    });
    for (auto *field : fields) {
        connect(field, qOverload<int>(&QSpinBox::valueChanged), this, [loadingValues, draftDirty, status](int) {
            if (!*loadingValues) {
                *draftDirty = true;
                status->setText(tr("配置已修改，未导出。"));
                status->show();
            }
        });
    }
    connect(load, &QPushButton::clicked, this, [=] {
        if (m_busy) return;
        QFileDialog::Options dialogOptions = QFileDialog::Options();
        if (QCoreApplication::instance() &&
            QCoreApplication::instance()->testAttribute(Qt::AA_DontUseNativeDialogs))
            dialogOptions |= QFileDialog::DontUseNativeDialog | QFileDialog::DontUseCustomDirectoryIcons;
        const QString path = QFileDialog::getOpenFileName(this, tr("导入配置"), {},
                                                        tr("Widetemp 配置 (*.wdcfg.json)"),
                                                        nullptr, dialogOptions);
        if (path.isEmpty())
            return;
        QString error;
        Batch values{};
        if (!DeviceConfigDraft::loadFull(path, values, error)) {
            UiDialogs::warning(this, tr("导入失败"), error);
            return;
        }
        full->show();
        full->setEnabled(true);
        displayValues(values);
        *draftDirty = true;
        syncControls();
        status->setText(tr("已导入配置，未写入设备。"));
        status->show();
    });
    connect(save, &QPushButton::clicked, this, [=] {
        if (m_busy || full->isHidden())
            return;
        bool nameOk = false;
        const auto values = currentValues(&nameOk);
        if (!nameOk) {
            UiDialogs::warning(this, tr("导出失败"),
                               tr("项目名称必须为 1 至 15 个可见 ASCII 字符（不含空格）。"));
            return;
        }
        QFileDialog dialog(this, tr("导出配置"), {}, tr("Widetemp 配置 (*.wdcfg.json)"));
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
        if (!DeviceConfigDraft::saveFull(dialog.selectedFiles().constFirst(), values, error)) {
            UiDialogs::warning(this, tr("导出失败"), error);
            return;
        }
        *draftDirty = false;
        status->setText(tr("配置已导出。"));
        status->show();
    });
}

void DeviceConfigDraftWidget::setEndpoint(const QString &endpoint)
{
    const auto key = QStringLiteral("deviceConfig/v2/") + endpoint;
    if (key == m_cacheKey) return;
    m_cacheKey = key;
    ++m_epoch;
    m_verified = false;
    loadCache();
}

void DeviceConfigDraftWidget::setConnected(bool online)
{
    if (m_connected == online) return;
    if (m_verified)
        findChild<QLabel *>("configDeviceSnapshot")->setText(tr("请重新读取设备。"));
    m_connected = online;
    if (!online)
        emit alarmThresholdsChanged(DeviceConfigDraft::Defaults[DeviceConfigDraft::TempWarn],
                                    DeviceConfigDraft::Defaults[DeviceConfigDraft::TempAlarm]);
    ++m_epoch;
    m_verified = false;
    syncControls();
}
