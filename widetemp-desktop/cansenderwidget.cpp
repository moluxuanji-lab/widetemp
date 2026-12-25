#include "cansenderwidget.h"
#include "ui_cansenderwidget.h"
#include "cansender.h"
#include "configmanager.h"
#include "dialoghelper.h"
#include "fluentui.h"
#include "networkmanager.h"
#include "stylehelper.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDebug>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHostAddress>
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
    config->addWidget(m_chkEnableSimulation);

    m_chkAllowHighTemp = new QCheckBox(tr("允许 ≥ 80 ℃ 高温仿真（需确认）"), this);
    m_chkAllowHighTemp->setObjectName(QStringLiteral("chkAllowHighTemp"));
    m_chkAllowHighTemp->setChecked(false);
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

    // 发送网卡选择
    auto *ifaceRow = new QWidget(this);
    auto *ifaceLayout = new QHBoxLayout(ifaceRow);
    ifaceLayout->setContentsMargins(0, 0, 0, 0);
    ifaceLayout->setSpacing(8);
    m_comboInterface = new QComboBox(ifaceRow);
    m_comboInterface->setObjectName(QStringLiteral("comboCanTxInterface"));
    m_comboInterface->setMaximumWidth(260);
    m_btnRefreshInterfaces = new QPushButton(tr("刷新网卡"), ifaceRow);
    m_btnRefreshInterfaces->setObjectName(QStringLiteral("btnRefreshCanTxInterfaces"));
    ifaceLayout->addWidget(m_comboInterface);
    ifaceLayout->addWidget(m_btnRefreshInterfaces);
    ifaceLayout->addStretch();
    auto *ifaceLabel = new QLabel(tr("发送网卡"));
    ifaceLabel->setBuddy(m_comboInterface);
    m_comboInterface->setAccessibleName(ifaceLabel->text());
    FluentUI::addFormRow(form, ifaceLabel, ifaceRow, m_comboInterface);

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
            ui->spinTemp->setRange(0, 200);
        } else {
            if (ui->spinTemp->value() > 79)
                ui->spinTemp->setValue(79);
            ui->spinTemp->setRange(0, 79);
        }
    });

    connect(m_btnRefreshInterfaces, &QPushButton::clicked, this, &cansenderwidget::refreshNetworkInterfaces);
    connect(m_comboInterface, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        applySelectedInterface();
    });

    refreshNetworkInterfaces();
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
    applySelectedInterface();
}

void cansenderwidget::refreshNetworkInterfaces()
{
    if (!m_comboInterface)
        return;
    QString desired = m_comboInterface->currentData().toString();
    if (m_comboInterface->count() == 0)
        desired = ConfigManager::savedNetworkSettings().canTxBindAddress;

    const QSignalBlocker blocker(m_comboInterface);
    m_comboInterface->clear();
    m_comboInterface->addItem(tr("自动（系统默认路由）"), QString());
    bool foundDesired = desired.isEmpty();
    const auto interfaces = NetworkManager::availableIpv4Interfaces();
    for (const auto &opt : interfaces) {
        m_comboInterface->addItem(opt.label, opt.address);
        if (opt.address == desired)
            foundDesired = true;
    }
    if (!desired.isEmpty() && !foundDesired) {
        m_comboInterface->addItem(tr("%1（当前未检测到）").arg(desired), desired);
    }
    const int idx = m_comboInterface->findData(desired);
    m_comboInterface->setCurrentIndex(idx >= 0 ? idx : 0);
    applySelectedInterface();
}

void cansenderwidget::applySelectedInterface()
{
    if (!m_sender || !m_comboInterface)
        return;
    const QString ip = m_comboInterface->currentData().toString().trimmed();
    m_sender->setBindAddress(ip.isEmpty() ? QHostAddress() : QHostAddress(ip));
}

void cansenderwidget::syncControls()
{
    const bool simEnabled = m_chkEnableSimulation && m_chkEnableSimulation->isChecked();
    ui->btnStartSend->setEnabled(simEnabled && !m_sending);
    ui->btnstopsend->setEnabled(m_sending);
}

void cansenderwidget::sendTick()
{
    if (!m_sender) {
        StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("▲ 发送失败：发送器未初始化"), QStringLiteral("red"));
        ui->lblSendStatus1->setText(tr("本帧未发送"));
        return;
    }
    if (m_sendTempFirst) {
        const quint8 tempC = static_cast<quint8>(ui->spinTemp->value());
        const quint8 cabinetNo = static_cast<quint8>(ui->comboCabinet->currentData().toInt());
        if (m_sender->sendTemperature(tempC, cabinetNo)) {
            StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("● 正在发送"), QStringLiteral("green"));
            ui->lblSendStatus1->setText(tr("发送温度：%1 ℃，电池柜 %2").arg(tempC).arg(cabinetNo));
        } else {
            StyleHelper::setLabelTextColor(
                ui->lblSendStatus,
                tr("▲ 发送失败：%1").arg(m_sender->lastError()),
                QStringLiteral("red"));
            ui->lblSendStatus1->setText(tr("本帧未发送"));
        }
    } else {
        const QDateTime now = QDateTime::currentDateTime();
        if (m_sender->sendTime(
                now.date().year(),
                now.date().month(),
                now.date().day(),
                now.time().hour(),
                now.time().minute(),
                now.time().second())) {
            StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("● 正在发送"), QStringLiteral("green"));
            ui->lblSendStatus1->setText(tr("发送时间：%1").arg(now.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))));
        } else {
            StyleHelper::setLabelTextColor(
                ui->lblSendStatus,
                tr("▲ 发送失败：%1").arg(m_sender->lastError()),
                QStringLiteral("red"));
            ui->lblSendStatus1->setText(tr("本帧未发送"));
        }
    }
    m_sendTempFirst = !m_sendTempFirst;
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

    applySelectedInterface();
    if (!m_sendTimer) {
        m_sendTimer = new QTimer(this);
        connect(m_sendTimer, &QTimer::timeout, this, &cansenderwidget::sendTick);
    }
    m_sending = true;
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
    m_sending = false;
    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("■ 已停止发送"), QStringLiteral("gray"));
    syncControls();
}
