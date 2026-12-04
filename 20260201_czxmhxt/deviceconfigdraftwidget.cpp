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

DeviceConfigDraftWidget::DeviceConfigDraftWidget(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    auto *device = new QGroupBox(tr("设备"), this);
    auto *deviceLayout = new QVBoxLayout(device);
    auto *notice = new QLabel(tr("当前仅支持本机文件。设备读取、写入和恢复默认尚未接入，此页面不会连接设备、修改设备配置或重启。"), device);
    notice->setWordWrap(true);
    deviceLayout->addWidget(notice);
    for (const auto &label : {tr("读取设备"), tr("写入设备"), tr("恢复设备默认")}) {
        auto *button = new QPushButton(label, device);
        button->setEnabled(false);
        deviceLayout->addWidget(button);
    }
    layout->addWidget(device);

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
