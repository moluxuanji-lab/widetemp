#include "firecontrolwidget.h"
#include "ui_firecontrolwidget.h"
#include "firecontrolsender.h"
#include "configmanager.h"

firecontrolwidget::firecontrolwidget(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::firecontrolwidget)
{
    ui->setupUi(this);
    m_timer = new QTimer(this);
    connect(m_timer, &QTimer::timeout, this, &firecontrolwidget::on_btnSendOnce_clicked);
}

firecontrolwidget::~firecontrolwidget()
{
    delete ui;
}

void firecontrolwidget::setSender(FireControlSender* sender)
{
    m_sender = sender;
    if (m_sender)
        ui->lblTargetInfo->setText("目标地址: 多播 239.255.60.82:7300");
    else
        ui->lblTargetInfo->setText("目标地址: 未设置");
}

quint8 firecontrolwidget::collectBatteryFireMask() {
    quint8 m = 0;
    if(ui->chkBatFire_1->isChecked()) m |= 0x01;
    if(ui->chkBatFire_2->isChecked()) m |= 0x02;
    if(ui->chkBatFire_3->isChecked()) m |= 0x04;
    if(ui->chkBatFire_4->isChecked()) m |= 0x08;
    return m;
}

quint8 firecontrolwidget::collectProbeIsolationMask() {
    quint8 m = 0;
    for(int i=0;i<8;++i){
        auto chk = findChild<QCheckBox*>(QString("chkProbeIso_%1").arg(i+1));
        if(chk && chk->isChecked()) m |= (1<<i);
    }
    return m;
}

quint8 firecontrolwidget::collectBatteryResetMask() {
    quint8 m = 0;
    if(ui->chkBatReset_1->isChecked()) m |= 0x01;
    if(ui->chkBatReset_2->isChecked()) m |= 0x02;
    if(ui->chkBatReset_3->isChecked()) m |= 0x04;
    if(ui->chkBatReset_4->isChecked()) m |= 0x08;
    return m;
}

void firecontrolwidget::on_btnStartSending_clicked()
{
    if (!m_sender) {
        ui->lblSendStatus->setText("❌ Sender未初始化");
        ui->lblSendStatus->setStyleSheet("color:red;");
        return;
    }

    m_timer->start(1000);
    ui->lblSendStatus->setText(
        QString("<img src=':/init/image/icon/start.png' "
                "style='max-width:20px;max-height:20px;'> "
                "<span style='color:blue;font-weight:bold;'>持续发送已启动</span>"));
}

void firecontrolwidget::on_btnStopSending_clicked()
{
    m_timer->stop();
    ui->lblSendStatus->setText(
        QString("<img src=':/init/image/icon/stop.png' "
                "style='max-width:20px;max-height:20px;'> "
                "<span style='color:orange;font-weight:bold;'>持续发送已停止</span>"));
}

void firecontrolwidget::on_btnSendOnce_clicked()
{
    if(!m_sender) {
        ui->lblSendStatus->setText(
            QString("<img src=':/init/image/icon/error.png' "
                    "style='max-width:20px;max-height:20px;'> "
                    "<span style='color:red;font-weight:bold;'>Sender未初始化</span>"));
        return;
    }

    m_sender->setBatteryFireMask(collectBatteryFireMask());
    m_sender->setProbeIsolationMask(collectProbeIsolationMask());
    m_sender->setBatteryResetMask(collectBatteryResetMask());
    m_sender->sendPacket();

    ui->lblSendStatus->setText(
        QString("<img src=':/init/image/icon/send.png' "
                "style='max-width:20px;max-height:20px;'> "
                "<span style='color:green;font-weight:bold;'>报文已发送</span>"));
}
