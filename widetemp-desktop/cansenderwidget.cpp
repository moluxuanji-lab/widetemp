#include <QHBoxLayout>
#include <QFormLayout>
#include <QLabel>
#include "fluentui.h"
#include "stylehelper.h"
#include "cansenderwidget.h"
#include "ui_cansenderwidget.h"
#include "cansender.h"
#include <QDateTime>
#include <QDebug>

cansenderwidget::cansenderwidget(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::cansenderwidget)
{
    ui->setupUi(this);
    auto *outer=new QVBoxLayout(this);
    outer->setContentsMargins(24,20,24,24);
    outer->setSpacing(12);
    outer->addWidget(FluentUI::title(tr("CAN 发送"),"page",this));
    auto *config=FluentUI::card(tr("发送参数"),this);
    auto *form=new QFormLayout;
    auto *temperatureBox=FluentUI::numberBox(ui->spinTemp,tr("降低温度值"),tr("提高温度值"),
                                              QStringLiteral("canTemperature"));
    const auto temperatureName=tr("温度值（℃）");
    auto *temperatureLabel=new QLabel(temperatureName);
    temperatureLabel->setBuddy(temperatureBox->focusProxy());
    temperatureBox->focusProxy()->setAccessibleName(temperatureName);
    form->addRow(temperatureLabel,temperatureBox);
    form->addRow(tr("电磁柜编号"),ui->comboCabinet);
    form->addRow(tr("本机时间"),ui->lblTimePreview);
    temperatureBox->setMaximumWidth(240);
    ui->comboCabinet->setMaximumWidth(240);
    config->addLayout(form);
    auto *buttons=new QHBoxLayout;
    buttons->setSpacing(8);
    buttons->addWidget(ui->btnStartSend);
    buttons->addWidget(ui->btnstopsend);
    buttons->addStretch();
    config->addLayout(buttons);
    outer->addWidget(config->parentWidget());
    auto *status=FluentUI::card(tr("发送状态"),this);
    status->addWidget(ui->lblSendStatus);
    status->addWidget(ui->lblSendStatus1);
    outer->addWidget(status->parentWidget());
    outer->addStretch();
    ui->verticalLayoutWidget->hide();
    ui->verticalLayoutWidget_2->hide();
    ui->label_3->hide();

    //温度设置控件初始化
    ui->spinTemp->setRange(0, 200);
    ui->spinTemp->setValue(60);
    //柜号下拉菜单初始化
    ui->comboCabinet->clear();
    for (int i = 1; i <= 4; ++i) {
        ui->comboCabinet->addItem(QString("%1号电磁柜").arg(i), i);
    }
    ui->comboCabinet->setCurrentIndex(0);
    ui->btnStartSend->setMinimumSize(92,32);
    ui->btnstopsend->setMinimumSize(92,32);

    //定时刷新预览时间标签
    QTimer* timerPreview = new QTimer(this);
    connect(timerPreview, &QTimer::timeout, this, [this] {
        QDateTime now = QDateTime::currentDateTime();
        ui->lblTimePreview->setText(now.toString("yyyy-MM-dd HH:mm:ss"));
    });
    timerPreview->start(1000);

    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("未开始发送"), QStringLiteral("gray"));
}

cansenderwidget::~cansenderwidget()
{
    delete ui;
}

void cansenderwidget::on_btnStartSend_clicked()
{
    if (!m_sender) {
        ui->lblSendStatus->setText("Sender未初始化");
        return;
    }

    if (!m_sendTimer) {
        m_sendTimer = new QTimer(this);
        connect(m_sendTimer, &QTimer::timeout, this, [this]() {
            if (m_sendTempFirst) {
                //发送温度报文
                quint8 tempRaw = static_cast<quint8>(ui->spinTemp->value());
                quint8 cabinetNo = static_cast<quint8>(ui->comboCabinet->currentData().toInt());
                m_sender->sendTemperature(tempRaw, cabinetNo);
                ui->lblSendStatus1->setText(
                    QString("发送温度: 原始值=%1, 柜号=%2").arg(tempRaw).arg(cabinetNo));
            } else {
                //发送时间报文
                QDateTime now = QDateTime::currentDateTime();
                m_sender->sendTime(
                    now.date().year(),
                    now.date().month(),
                    now.date().day(),
                    now.time().hour(),
                    now.time().minute(),
                    now.time().second()
                    );
                ui->lblSendStatus1->setText(
                    QString("发送时间: %1").arg(now.toString("yyyy-MM-dd HH:mm:ss")));
            }
            m_sendTempFirst = !m_sendTempFirst;
        });
    }

    m_sendTimer->start(1000); //每秒调用一次 timeout（交替发送）
    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("正在发送"), QStringLiteral("blue"));

}

void cansenderwidget::on_btnstopsend_clicked()
{
    if (m_sendTimer && m_sendTimer->isActive()) m_sendTimer->stop();

    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("持续发送已停止"), QStringLiteral("orange"));
}
