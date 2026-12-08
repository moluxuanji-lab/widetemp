#include <QGridLayout>
#include <QHBoxLayout>
#include "fluentui.h"
#include "stylehelper.h"
#include "firecontrolwidget.h"
#include "ui_firecontrolwidget.h"
#include "firecontrolsender.h"
#include "configmanager.h"

firecontrolwidget::firecontrolwidget(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::firecontrolwidget)
{
    ui->setupUi(this);
    delete ui->gridLayout_2;
    for(auto *old : findChildren<QWidget *>(QString(),Qt::FindDirectChildrenOnly)) old->hide();
    auto *outer=new QVBoxLayout(this);
    outer->setContentsMargins(24,20,24,24);
    outer->setSpacing(12);
    outer->addWidget(FluentUI::title(tr("灭火控制与复位"),"page",this));
    auto *selection=FluentUI::card(tr("控制选项"),this);
    auto *grid=new QGridLayout;
    const QStringList headings={tr("灭火"),tr("探测器隔离"),tr("复位")};
    const QStringList keys={QStringLiteral("chkBatFire_"),QStringLiteral("chkProbeIso_"),QStringLiteral("chkBatReset_")};
    for(int col=0;col<keys.size();++col){
        grid->addWidget(FluentUI::title(headings.at(col),"section",this),0,col);
        for(int i=1;i<=(col==1 ? 8 : 4);++i) {
            auto *box=findChild<QCheckBox *>(keys.at(col)+QString::number(i));
            grid->addWidget(box,i,col);
            box->show();
        }
        grid->setColumnStretch(col,1);
    }
    selection->addLayout(grid);
    outer->addWidget(selection->parentWidget());
    auto *commands=FluentUI::card(tr("发送"),this);
    ui->lblTargetInfo->setWordWrap(true);
    commands->addWidget(ui->lblTargetInfo);
    commands->addWidget(ui->lblSendStatus);
    ui->lblTargetInfo->show();
    ui->lblSendStatus->show();
    auto *buttons=new QHBoxLayout;
    buttons->setSpacing(8);
    for(auto *button : {ui->btnSendOnce,ui->btnStartSending,ui->btnStopSending}) {
        buttons->addWidget(button);
        button->show();
    }
    buttons->addStretch();
    commands->addLayout(buttons);
    outer->addWidget(commands->parentWidget());
    outer->addStretch();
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
        return;
    }

    m_timer->start(1000);
    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("持续发送已启动"), QStringLiteral("blue"));
}

void firecontrolwidget::on_btnStopSending_clicked()
{
    m_timer->stop();
    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("持续发送已停止"), QStringLiteral("orange"));
}

void firecontrolwidget::on_btnSendOnce_clicked()
{
    if(!m_sender) {
        StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("Sender未初始化"), QStringLiteral("red"));
        return;
    }

    m_sender->setBatteryFireMask(collectBatteryFireMask());
    m_sender->setProbeIsolationMask(collectProbeIsolationMask());
    m_sender->setBatteryResetMask(collectBatteryResetMask());
    m_sender->sendPacket();

    StyleHelper::setLabelTextColor(ui->lblSendStatus, tr("报文已发送"), QStringLiteral("green"));
}
