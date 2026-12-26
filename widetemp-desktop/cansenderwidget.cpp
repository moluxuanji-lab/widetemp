#include "cansenderwidget.h"
#include "ui_cansenderwidget.h"
#include "cansender.h"
#include "dialoghelper.h"
#include "fluentui.h"
#include "stylehelper.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDebug>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>

cansenderwidget::cansenderwidget(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::cansenderwidget)
{
    ui->setupUi(this);
    setMaximumWidth(984);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(24, 20, 24, 24);
    outer->setSpacing(12);
    outer->addWidget(FluentUI::title(tr("CAN 发送"), "page", this));

    auto *warningLabel = new QLabel(
        tr("▲ 警示：仅限台架。接真实控制器时，高温帧可能引发真实火警与喷放；时间帧改写控制器时钟。"),
        this);
    warningLabel->setObjectName(QStringLiteral("canSenderSimWarning"));
    warningLabel->setWordWrap(true);
    warningLabel->setTextFormat(Qt::PlainText);
    StyleHelper::setLabelTextColor(warningLabel, warningLabel->text(), QStringLiteral("red"));
    outer->addWidget(warningLabel);

    auto *config = FluentUI::card(tr("仿真参数"), this);
    auto *form = new QFormLayout;
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);

    m_chkEnableSimulation = new QCheckBox(tr("启用仿真发送（需确认）"), this);
    m_chkEnableSimulation->setObjectName(QStringLiteral("chkEnableSimulation"));
    m_chkEnableSimulation->setChecked(false);
    m_chkEnableSimulation->setEnabled(false);
    config->addWidget(m_chkEnableSimulation);

    m_chkAllowHighTemp = new QCheckBox(tr("允许 ≥ 80 ℃ 高温仿真（需确认）"), this);
    m_chkAllowHighTemp->setObjectName(QStringLiteral("chkAllowHighTemp"));
    m_chkAllowHighTemp->setChecked(false);
    m_chkAllowHighTemp->setEnabled(false);
    config->addWidget(m_chkAllowHighTemp);

    // 温度设置控件初始化（默认常温 25 ℃，未勾选高温许可时限制在 0..79 ℃）
    ui->spinTemp->setRange(0, 79);
    ui->spinTemp->setValue(25);
    auto *temperatureBox = FluentUI::numberBox(
        ui->spinTemp, tr("降低温度值"), tr("提高温度值"), QStringLiteral("canTemperature"));
    const auto temperatureName = tr("温度值（℃）");
    auto *temperatureLabel = new QLabel(temperatureName);
    temperatureLabel->setBuddy(temperatureBox->focusProxy());
    temperatureBox->focusProxy()->setAccessibleName(temperatureName);
    temperatureBox->setMaximumWidth(160);
    FluentUI::addFormRow(form, temperatureLabel, temperatureBox);

    // 电池柜下拉菜单初始化
    ui->comboCabinet->clear();
    for (int i = 1; i <= 4; ++i)
        ui->comboCabinet->addItem(tr("%1号电池柜").arg(i), i);
    ui->comboCabinet->setCurrentIndex(0);
    ui->comboCabinet->setMaximumWidth(240);
    FluentUI::addFormRow(form, tr("电池柜编号"), ui->comboCabinet);

    form->addRow(tr("本机时间"), ui->lblTimePreview);
    config->addLayout(form);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    ui->btnStartSend->setMinimumSize(92, 32);
    ui->btnStartSend->setProperty("primary", true);
    ui->btnstopsend->setMinimumSize(92, 32);
    buttons->addWidget(ui->btnStartSend);
    buttons->addWidget(ui->btnstopsend);
    buttons->addStretch();
    config->addLayout(buttons);
    outer->addWidget(config->parentWidget());

    auto *status = FluentUI::card(tr("发送状态"), this);
    ui->lblSendStatus->setWordWrap(true);
    ui->lblSendStatus1->setWordWrap(true);
    status->addWidget(ui->lblSendStatus);
    status->addWidget(ui->lblSendStatus1);
    outer->addWidget(status->parentWidget());
    outer->addStretch();

    ui->verticalLayoutWidget->hide();
    ui->verticalLayoutWidget_2->hide();
    ui->label_3->hide();

    // 定时刷新预览时间标签
    auto *timerPreview = new QTimer(this);
    connect(timerPreview, &QTimer::timeout, this, [this] {
        ui->lblTimePreview->setText(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    });
    timerPreview->start(1000);
    ui->lblTimePreview->setText(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));

    connect(m_chkEnableSimulation, &QCheckBox::toggled, this, [this](bool checked) {
        if (checked) {
            const bool confirmed = UiDialogs::confirm(
                this,
                tr("启用仿真发送？"),
                tr("仅限台架。将发送 BMS 温度帧和时间帧。\n接真实控制器时，高温帧可能引发真实火警与喷放；时间帧改写控制器时钟。"),
                tr("启用仿真"),
                tr("取消"),
                QMessageBox::Warning);
            if (!confirmed) {
                const QSignalBlocker blocker(m_chkEnableSimulation);
                m_chkEnableSimulation->setChecked(false);
                syncControls();
                return;
            }
        } else if (m_sending) {
            on_btnstopsend_clicked();
        }
        syncControls();
    });

    connect(m_chkAllowHighTemp, &QCheckBox::toggled, this, [this](bool checked) {
        if (checked) {
            const bool confirmed = UiDialogs::confirm(
                this,
                tr("允许 ≥ 80 ℃ 高温仿真？"),
                tr("仅限台架。≥ 80 ℃ 可能触发一级或二级火警，甚至真实喷放。"),
                tr("允许高温"),
                tr("取消"),
                QMessageBox::Warning);
            if (!confirmed) {
                const QSignalBlocker blocker(m_chkAllowHighTemp);
                m_chkAllowHighTemp->setChecked(false);
                return;
            }
            FluentUI::setNumberBoxRange(ui->spinTemp, 0, 200);
        } else {
            if (ui->spinTemp->value() > 79)
                ui->spinTemp->setValue(79);
            FluentUI::setNumberBoxRange(ui->spinTemp, 0, 79);
        }
    });

    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("■ 未开始发送"), QStringLiteral("gray"));
    syncControls();
}

cansenderwidget::~cansenderwidget()
{
    delete ui;
}

void cansenderwidget::setSender(CanSender *sender)
{
    m_sender = sender;
    auto *bus=sender->bus;
    const auto refresh=[this,bus] {
        if (!bus->writable()) {
            on_btnstopsend_clicked();
            m_chkEnableSimulation->setChecked(false);
            m_chkAllowHighTemp->setChecked(false);
        }
        m_chkEnableSimulation->setEnabled(bus->writable());
        m_chkAllowHighTemp->setEnabled(bus->writable());
        ui->lblSendStatus1->setText(bus->ready() ? bus->status() : tr("请先在 CAN 网关打开通道"));
        syncControls();
    };
    connect(bus,&CanBus::changed,this,refresh);
    connect(bus,&CanBus::transmitted,this,[this](bool ok) {
        if (!m_sending) { syncControls(); return; }
        if (!ok) {
            on_btnstopsend_clicked();
            StyleHelper::setLabelTextColor(ui->lblSendStatus,tr("▲ 发送失败，已停止"),"red");
            ui->lblSendStatus1->setText(tr("请检查 CAN 连接与波特率"));
        } else {
            ui->lblSendStatus1->setText(pendingText);
        }
    });
    refresh();
}

void cansenderwidget::syncControls()
{
    const bool ready=m_sender && m_sender->bus->writable() && !m_sender->bus->pending();
    ui->btnStartSend->setEnabled(ready && m_chkEnableSimulation->isChecked() && !m_sending);
    ui->btnstopsend->setEnabled(m_sending);
}

void cansenderwidget::sendTick()
{
    if (!m_sending || m_sender->bus->pending()) return;
    bool queued;
    if (m_sendTempFirst) {
        const auto temp=ui->spinTemp->value();
        const auto cabinet=ui->comboCabinet->currentData().toInt();
        pendingText=tr("发送温度：%1 ℃，电池柜 %2").arg(temp).arg(cabinet);
        queued=m_sender->sendTemperature(temp,cabinet);
    } else {
        const auto now=QDateTime::currentDateTime();
        const auto date=now.date();
        const auto time=now.time();
        pendingText=tr("发送时间：%1").arg(now.toString("yyyy-MM-dd HH:mm:ss"));
        queued=m_sender->sendTime(date.year(),date.month(),date.day(),time.hour(),time.minute(),time.second());
    }
    if (!queued) on_btnstopsend_clicked();
    m_sendTempFirst=!m_sendTempFirst;
}

void cansenderwidget::on_btnStartSend_clicked()
{
    if (!m_chkEnableSimulation || !m_chkEnableSimulation->isChecked()) {
        StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("▲ 请先启用仿真发送"), QStringLiteral("orange"));
        syncControls();
        return;
    }
    if (!m_sender) {
        StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("▲ 发送失败：发送器未初始化"), QStringLiteral("red"));
        ui->lblSendStatus1->setText(tr("本帧未发送"));
        return;
    }
    if (m_sending)
        return;

    if (!m_sender->bus->writable() || m_sender->bus->pending()) return;
    m_sendTempFirst=true;
    if (!m_sendTimer) {
        m_sendTimer = new QTimer(this);
        connect(m_sendTimer, &QTimer::timeout, this, &cansenderwidget::sendTick);
    }
    m_sending = true;
    emit sendingChanged(true);
    m_sendTimer->start(1000);
    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("● 正在发送"), QStringLiteral("green"));
    syncControls();
}

void cansenderwidget::on_btnstopsend_clicked()
{
    if (m_sendTimer && m_sendTimer->isActive())
        m_sendTimer->stop();
    if (!m_sending)
        return;
    m_sender->bus->cancelPending();
    m_sending = false;
    emit sendingChanged(false);
    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("■ 已停止发送"), QStringLiteral("gray"));
    syncControls();
}
