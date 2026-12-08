#include "canreceiverwidget.h"
#include "ui_canreceiverwidget.h"
#include "stylehelper.h"

canreceiverwidget::canreceiverwidget(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::canreceiverwidget)
{
    ui->setupUi(this);
    ui->lblDiverterValve->setVisible(false);
    ui->label_4->setVisible(false);
    ui->lblBmsOffline->setVisible(false);
    ui->label_11->setVisible(false);

    ui->label_status->setText(
        QString("<img src=':/init/image/icon/nostart.png' "
                "style='max-width:35px;max-height:35px;'> "
                "<span style='color:red;font-weight:bold;'>尚未开始监控</span>")
        );

    ui->label_CANtoUDP->setText(
        QString("<img src=':/init/image/icon/unknown.png' "
                "style='max-width:35px;max-height:35px;'> "
                "<span style='color:gray;font-weight:bold;'>等待数据</span>")
        );
    initCanStatusUi();
}

canreceiverwidget::~canreceiverwidget()
{
    delete ui;
}

void canreceiverwidget::initCanStatusUi()
{
    //公共字段
    StyleHelper::setLabelTextColor(ui->lblSwVersion, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->label_lifesignal, "——", QString("gray"));

    StyleHelper::setLabelTextColor(ui->lblSysAlarmState1, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblSysAlarmState2, "——", QString("gray"));

    StyleHelper::setLabelTextColor(ui->lblBmsOffline, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblValveStartedCommon, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblProbeOfflineCommon, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblAgentLeak, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblDiverterValve, "——", QString("gray"));

    StyleHelper::setLabelTextColor(ui->lblTempSensorFaultCommon, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblCoSensorFaultCommon, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblSmokeSensorFaultCommon, "——", QString("gray"));

    StyleHelper::setLabelTextColor(ui->lblSourceIP, "——", QString("gray"));

    for (int i = 0; i < 8; ++i) {
        if (auto lbl = findChild<QLabel*>(QString("lblTemp_%1").arg(i+1)))
            StyleHelper::setLabelTextColor(lbl, "——", QString("gray"));
        if (auto lbl = findChild<QLabel*>(QString("lblCO_%1").arg(i+1)))
            StyleHelper::setLabelTextColor(lbl, "——", QString("gray"));
    }

    //8 个探头的 5 类状态
    for (int i = 0; i < 8; ++i) {
        if (auto lbl = findChild<QLabel*>(QString("lblProbeFire_%1").arg(i+1)))
            StyleHelper::setLabelTextColor(lbl, "——", QString("gray"));
        if (auto lbl = findChild<QLabel*>(QString("lblProbeOffline_%1").arg(i+1)))
            StyleHelper::setLabelTextColor(lbl, "——", QString("gray"));
        if (auto lbl = findChild<QLabel*>(QString("lblProbeTempFault_%1").arg(i+1)))
            StyleHelper::setLabelTextColor(lbl, "——", QString("gray"));
        if (auto lbl = findChild<QLabel*>(QString("lblProbeCoFault_%1").arg(i+1)))
            StyleHelper::setLabelTextColor(lbl, "——", QString("gray"));
        if (auto lbl = findChild<QLabel*>(QString("lblProbeSmokeFault_%1").arg(i+1)))
            StyleHelper::setLabelTextColor(lbl, "——", QString("gray"));
    }

    //CAN 接收状态图标（断线/停止时也应回到等待）
    ui->label_CANtoUDP->setText(
        QString("<img src=':/init/image/icon/unknown.png' "
                "style='max-width:35px;max-height:35px;'> "
                "<span style='color:gray;font-weight:bold;'>等待CAN数据</span>")
        );
}

void canreceiverwidget::updateUi(const CanProbePacket &pkt,
                                 const QString &senderIp)
{
    //固定为白色（用 QString 显式指定颜色版本）
    StyleHelper::setLabelTextColor(ui->lblSwVersion,
                                   QString::number(pkt.swVersion, 'f', 1),
                                   QString("white"));
    //StyleHelper::setLabelTextColor(ui->label_lifesignal,
    //                                QString::number(pkt.heartbeat),
    //                                QString("white"));

    for (int i = 0; i < 8; ++i) {
        auto lblT = findChild<QLabel*>(QString("lblTemp_%1").arg(i+1));
        auto lblC = findChild<QLabel*>(QString("lblCO_%1").arg(i+1));
        //温度：raw - 40
        if (lblT) {
            int t = int(pkt.tempRawByProbe[i]) - 40;
            StyleHelper::setLabelTextColor(lblT, QString::number(t), QString("white"));
        }
        //CO：raw * 10
        if (lblC) {
            int co = int(pkt.coRawByProbe[i]) * 10;
            StyleHelper::setLabelTextColor(lblC, QString::number(co), QString("white"));
        }
    }
    //系统报警状态1（Byte1 bit7-6）
    QString txtS1 = "——", colorS1 = "gray";
    if (pkt.sysAlarmState1 == 0) { txtS1 = "正常";          colorS1 = "white"; }
    else if (pkt.sysAlarmState1 == 1) { txtS1 = "火警"; colorS1 = "red";   }
    StyleHelper::setLabelTextColor(ui->lblSysAlarmState1, txtS1, QString(colorS1));

    //系统报警状态2（Byte2 bit7-6）
    QString txtS2 = "——", colorS2 = "gray";
    if (pkt.sysAlarmState2 == 0) { txtS2 = "正常";          colorS2 = "white"; }
    else if (pkt.sysAlarmState2 == 1) { txtS2 = "1级火警"; colorS2 = "red";   }
    else if (pkt.sysAlarmState2 == 2) { txtS2 = "2级火警"; colorS2 = "red";   }
    StyleHelper::setLabelTextColor(ui->lblSysAlarmState2, txtS2, QString(colorS2));

    // 0白 / 1红 / 其他灰
    auto setFlag01Gray = [&](QLabel* lbl, bool val, const QString& txt0, const QString& txt1){
        QString color = "gray", txt = "——";
        if (!val) { color = "white"; txt = txt0; }
        else { color = "red"; txt = txt1; }
        StyleHelper::setLabelTextColor(lbl, txt, QString(color));
    };
    setFlag01Gray(ui->lblBmsOffline, pkt.bmsOffline, "正常", "离线");
    setFlag01Gray(ui->lblValveStartedCommon, pkt.valveStartedCommon, "未启动", "启动");
    setFlag01Gray(ui->lblProbeOfflineCommon, pkt.probeOfflineCommon, "正常", "离线");
    setFlag01Gray(ui->lblAgentLeak, pkt.agentLeak, "正常", "泄漏");
    setFlag01Gray(ui->lblDiverterValve, pkt.diverterValve, "未启动", "启动");

    //公共故障状态
    auto setFault = [&](QLabel* lbl, bool fault){
        QString color = "gray", txt = "——";
        if (!fault) { txt = "正常"; color = "white"; }
        else { txt = "故障"; color = "red"; }
        StyleHelper::setLabelTextColor(lbl, txt, QString(color));
    };
    setFault(ui->lblTempSensorFaultCommon, pkt.tempSensorFaultCommon);
    setFault(ui->lblCoSensorFaultCommon, pkt.coSensorFaultCommon);
    setFault(ui->lblSmokeSensorFaultCommon, pkt.smokeSensorFaultCommon);

    //每个探头五类状态
    auto setProbeBinary = [&](QLabel* lbl, bool flag,
                              const QString& txt0, const QString& txt1)
    {
        QString color = "gray", txt = "——";
        if (!flag) { txt = txt0; color = "white"; }
        else { txt = txt1; color = "red"; }
        StyleHelper::setLabelTextColor(lbl, txt, QString(color));
    };

    for (int i = 0; i < 8; ++i) {
        setProbeBinary(findChild<QLabel*>(QString("lblProbeFire_%1").arg(i+1)),
                       pkt.probeFire[i], "正常", "火警");
        setProbeBinary(findChild<QLabel*>(QString("lblProbeOffline_%1").arg(i+1)),
                       pkt.probeOffline[i], "正常", "离线");
        setProbeBinary(findChild<QLabel*>(QString("lblProbeTempFault_%1").arg(i+1)),
                       pkt.probeTempFault[i], "正常", "故障");
        setProbeBinary(findChild<QLabel*>(QString("lblProbeCoFault_%1").arg(i+1)),
                       pkt.probeCoFault[i], "正常", "故障");
        setProbeBinary(findChild<QLabel*>(QString("lblProbeSmokeFault_%1").arg(i+1)),
                       pkt.probeSmokeFault[i], "正常", "故障");
    }

    //来源 IP 灰色
    StyleHelper::setLabelTextColor(ui->lblSourceIP, senderIp, QString("white"));
    if (m_monitoring)
    {
        ui->label_CANtoUDP->setText(
            QString("<img src=':/init/image/icon/online.png' "
                    "style='max-width:35px;max-height:35px;'> "
                    "<span style='color:green;font-weight:bold;'>已接收CAN数据</span>")
            );
    }
}


void canreceiverwidget::updateHeartbeat(quint8 hb, const QString& senderIp)
{
    StyleHelper::setLabelTextColor(ui->label_lifesignal,
                                   QString::number(hb),
                                   QString("white"));
    StyleHelper::setLabelTextColor(ui->lblSourceIP, senderIp, QString("white"));

    if (m_monitoring) {
        ui->label_CANtoUDP->setText(
            QString("<img src=':/init/image/icon/online.png' "
                    "style='max-width:35px;max-height:35px;'> "
                    "<span style='color:green;font-weight:bold;'>已接收CAN数据</span>")
            );
    }
}

void canreceiverwidget::on_pushButton_startMonitor_clicked()
{
    if (!m_controller) return;

    m_controller->startCanMonitoring();

    m_monitoring = true;
    ui->label_status->setText(
        QString("<img src=':/init/image/icon/start.png' "
                "style='max-width:35px;max-height:35px;'> "
                "<span style='color:green;font-weight:bold;'>已开始监控</span>")
        );

    // 如果还没有CAN数据，则设置 label_CANtoUDP
    ui->label_CANtoUDP->setText(
        QString("<img src=':/init/image/icon/unknown.png' "
                "style='max-width:35px;max-height:35px;'> "
                "<span style='color:gray;font-weight:bold;'>等待CAN数据</span>")
        );
}

void canreceiverwidget::on_pushButton_stopMonitor_clicked()
{
    if (!m_controller) return;

    m_controller->stopCanMonitoring();

    m_monitoring = false;
    ui->label_status->setText(
        QString("<img src=':/init/image/icon/stop.png' "
                "style='max-width:35px;max-height:35px;'> "
                "<span style='color:red;font-weight:bold;'>已停止监控</span>")
        );
}
