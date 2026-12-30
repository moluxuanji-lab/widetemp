#include "cansenderwidget.h"
#include "ui_cansenderwidget.h"
#include "cansender.h"
#include "dialoghelper.h"
#include "deviceconfigdraft.h"
#include "fluentui.h"
#include "stylehelper.h"

#include <QButtonGroup>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QIntValidator>
#include <QPushButton>

cansenderwidget::cansenderwidget(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::cansenderwidget)
{
    ui->setupUi(this);
    setMaximumWidth(FluentUI::NarrowPageMaxWidth);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(24, 12, 24, 24);
    outer->setSpacing(12);
    outer->addWidget(FluentUI::title(tr("CAN 发送"), "page", this));

    auto *config = FluentUI::card(tr("温度与校时"), this);
    config->parentWidget()->setMaximumWidth(FluentUI::NarrowPageMaxWidth);
    outer->addWidget(config->parentWidget());
    config->setSpacing(12);
    presets = new QButtonGroup(this);
    auto *row = new QBoxLayout(QBoxLayout::LeftToRight);
    row->setSpacing(8);
    for (int level = 0; level < 3; ++level) {
        auto *button = new QPushButton(this);
        button->setObjectName(QStringLiteral("temperatureLevel%1").arg(level));
        button->setProperty("temperaturePreset", true);
        button->setCheckable(true);
        button->setMinimumHeight(60);
        presets->addButton(button, level);
        row->addWidget(button);
    }
    presets->button(0)->setText(tr("常温\n25 ℃"));
    presets->button(0)->setProperty("degrees", 25);
    config->addLayout(row);

    auto *parameters = new QFormLayout;
    parameters->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    parameters->setHorizontalSpacing(16);
    parameters->setVerticalSpacing(12);
    auto *label = new QLabel(tr("温度（℃）"), this);
    temperatureEdit = new QLineEdit(this);
    temperatureEdit->setObjectName(QStringLiteral("canTemperature"));
    temperatureEdit->setMaximumWidth(136);
    temperatureEdit->setAccessibleName(label->text());
    temperatureEdit->setPlaceholderText(tr("0–200"));
    temperatureEdit->setToolTip(tr("请输入 0–200 的整数"));
    temperatureEdit->setValidator(new QIntValidator(0, 200, temperatureEdit));
    label->setBuddy(temperatureEdit);
    FluentUI::addFormRow(parameters, label, temperatureEdit);
    parameters->addRow(tr("校时时间"), ui->lblTimePreview);
    config->addLayout(parameters);

    connect(presets, &QButtonGroup::idClicked, this, &cansenderwidget::applyPreset);
    connect(temperatureEdit, &QLineEdit::textEdited, this, [this] {
        if (auto *selected = presets->checkedButton()) {
            presets->setExclusive(false);
            selected->setChecked(false);
            presets->setExclusive(true);
        }
    });
    connect(temperatureEdit, &QLineEdit::textChanged, this, &cansenderwidget::syncControls);
    applyPreset(0);
    setAlarmThresholds(DeviceConfigDraft::Defaults[DeviceConfigDraft::TempWarn],
                       DeviceConfigDraft::Defaults[DeviceConfigDraft::TempAlarm]);
    auto *buttons = new QBoxLayout(QBoxLayout::LeftToRight);
    buttons->setSpacing(8);
    ui->btnStartSend->setMinimumSize(92, 32);
    ui->btnStartSend->setProperty("primary", true);
    ui->btnstopsend->setMinimumSize(92, 32);
    buttons->addWidget(ui->btnStartSend);
    buttons->addWidget(ui->btnstopsend);
    buttons->addWidget(ui->lblSendStatus, 1, Qt::AlignLeft | Qt::AlignVCenter);
    config->addLayout(buttons);
    new FluentUI::ResizeObserver(this, [this, outer, row, buttons] {
        const int edge = width()<600 ? 16 : 24;
        outer->setContentsMargins(edge,12,edge,edge);
        const bool stacked = width() < 360;
        row->setDirection(stacked ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        buttons->setDirection(stacked ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    });
    ui->lblSendStatus->setWordWrap(true);
    ui->lblSendStatus1->setWordWrap(true);
    ui->lblSendStatus1->setProperty("tone","muted");
    config->addWidget(ui->lblSendStatus1);
    outer->addStretch();

    // 定时刷新预览时间标签
    auto *timerPreview = new QTimer(this);
    connect(timerPreview, &QTimer::timeout, this, [this] {
        ui->lblTimePreview->setText(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    });
    timerPreview->start(1000);
    ui->lblTimePreview->setText(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));

    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("■ 未开始发送"), QStringLiteral("gray"));
    syncControls();
}

cansenderwidget::~cansenderwidget()
{
    delete ui;
}

void cansenderwidget::applyPreset(int level)
{
    auto *button = presets->button(level);
    button->setChecked(true);
    temperatureEdit->setText(QString::number(button->property("degrees").toInt()));
}

int cansenderwidget::selectedTemperature() const
{
    bool ok = false;
    const int value = temperatureEdit->text().toInt(&ok);
    return ok && temperatureEdit->hasAcceptableInput() && value >= 0 && value <= 200 ? value : -1;
}

void cansenderwidget::setAlarmThresholds(int warning, int alarm)
{
    if (warning < 1 || warning >= alarm || alarm > 200) return;
    auto *first = presets->button(1);
    auto *second = presets->button(2);
    if (first->property("degrees").toInt() == warning
        && second->property("degrees").toInt() == alarm) return;
    // A pending confirmation must never authorize a different preset value.
    ++sendRevision;
    if (m_sending && presets->checkedId() != 0)
        on_btnstopsend_clicked();
    first->setProperty("degrees", warning);
    first->setText(tr("1级火警\n%1 ℃").arg(warning));
    second->setProperty("degrees", alarm);
    second->setText(tr("2级火警\n%1 ℃").arg(alarm));
    if (presets->checkedId() > 0) applyPreset(presets->checkedId());
}

void cansenderwidget::setSender(CanSender *sender)
{
    m_sender = sender;
    auto *bus=sender->bus;
    const auto refresh=[this,bus] {
        if (!bus->writable()) {
            ++sendRevision;
            on_btnstopsend_clicked();
            applyPreset(0);
        }
        ui->lblSendStatus1->setText(bus->ready() ? bus->status() : tr("请先在 CAN 网关打开通道"));
        syncControls();
    };
    connect(bus,&CanBus::changed,this,refresh);
    connect(bus,&CanBus::transmitted,this,[this](CanBus::TxKind kind, bool ok) {
        // An encode submission shares the bus; its result belongs to the
        // encoding page, not to the continuous heartbeat.
        if (kind != CanBus::TxKind::Heartbeat) return;
        if (!m_sending) { syncControls(); return; }
        if (!ok) {
            on_btnstopsend_clicked();
            StyleHelper::setLabelTextColor(ui->lblSendStatus,tr("发送失败，已停止"),"red");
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
    for (auto *button : presets->buttons())
        button->setEnabled(!confirming);
    temperatureEdit->setEnabled(!confirming);
    const bool valid = selectedTemperature() >= 0;
    ui->btnStartSend->setEnabled(ready && !confirming && !m_sending && valid);
    ui->btnstopsend->setEnabled(m_sending);
    if (m_sending) {
        StyleHelper::setLabelTextColor(ui->lblSendStatus,
            valid ? tr("● 正在发送") : tr("仅校时，等待有效温度"),
            valid ? QStringLiteral("green") : QStringLiteral("orange"));
    }
}

void cansenderwidget::sendTick()
{
    if (!m_sending) return;
    if (!m_sender->bus->writable()) {
        on_btnstopsend_clicked();
        return;
    }
    if (m_sender->bus->pending()) return;
    // A detector encode waits on the detector inside the same TX queue; the
    // heartbeat frame simply skips this tick and resumes on the next one.
    if (m_sender->bus->encodeActive()) return;
    bool queued;
    if (m_sendTempFirst) {
        const int temperature = selectedTemperature();
        if (temperature < 0) {
            m_sendTempFirst = false;
            return;
        }
        pendingText=tr("发送温度：%1 ℃").arg(temperature);
        queued=m_sender->sendTemperature(temperature);
    } else {
        const auto now=QDateTime::currentDateTime();
        const auto date=now.date();
        const auto time=now.time();
        pendingText=tr("发送时间：%1").arg(now.toString("yyyy-MM-dd HH:mm:ss"));
        queued=m_sender->sendTime(date.year(),date.month(),date.day(),time.hour(),time.minute(),time.second());
    }
    if (!queued) {
        on_btnstopsend_clicked();
        return;
    }
    m_sendTempFirst=!m_sendTempFirst;
}

void cansenderwidget::on_btnStartSend_clicked()
{
    if (confirming || m_sending || !m_sender) return;
    auto *bus = m_sender->bus;
    const auto temperature = selectedTemperature();
    if (!bus->writable() || bus->pending() || temperature < 0) return;
    const auto revision = sendRevision;
    confirming = true;
    syncControls();
    const bool accepted = UiDialogs::confirm(this, tr("CAN 发送"),
        tr("将持续发送温度并校时。输入中的有效数值和预设温度会自动发送，可能触发真实火警与喷放。确认开始发送？"),
        tr("开始发送"), tr("取消"), QMessageBox::Warning, {}, QMessageBox::Yes, true);
    confirming = false;
    syncControls();
    if (!accepted || revision != sendRevision || !bus->writable() || bus->pending()
        || temperature != selectedTemperature()) return;
    m_sendTempFirst=true;
    if (!m_sendTimer) {
        m_sendTimer = new QTimer(this);
        connect(m_sendTimer, &QTimer::timeout, this, &cansenderwidget::sendTick);
    }
    m_sending = true;
    emit sendingChanged(true);
    // Alternate temperature and time, one frame of each type per second.
    m_sendTimer->setTimerType(Qt::PreciseTimer);
    m_sendTimer->start(500);
    syncControls();
}

void cansenderwidget::on_btnstopsend_clicked()
{
    if (m_sendTimer && m_sendTimer->isActive())
        m_sendTimer->stop();
    if (!m_sending)
        return;
    m_sending = false;
    // Stopping the heartbeat must not kill an encode script running on the
    // same queue; that submitter owns its cancellation.
    if (!m_sender->bus->encodeActive())
        m_sender->bus->cancelPending();
    ui->lblSendStatus1->clear();
    emit sendingChanged(false);
    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("■ 已停止发送"), QStringLiteral("gray"));
    syncControls();
}
