#include <QGridLayout>
#include <QHBoxLayout>
#include <initializer_list>
#include <utility>
#include "fluentui.h"
#include "canreceiverwidget.h"
#include "ui_canreceiverwidget.h"
#include "stylehelper.h"

canreceiverwidget::canreceiverwidget(MainController &controller, QWidget *parent) :
    QWidget(parent),
    ui(new Ui::canreceiverwidget),
    m_controller(controller)
{
    ui->setupUi(this);
    connect(controller.m_canReceiver, &CanReceiver::signalUpdateCanUi,
            this, &canreceiverwidget::updateUi);
    connect(controller.m_canReceiver, &CanReceiver::signalCanOffline,
            this, &canreceiverwidget::initCanStatusUi);
    connect(&controller, &MainController::signalCanListenError,
            this, &canreceiverwidget::onCanListenError);
    delete ui->gridLayout_5;
    for(auto *old : findChildren<QWidget *>(QString(),Qt::FindDirectChildrenOnly)) old->hide();
    auto *outer=new QVBoxLayout(this);
    outer->setContentsMargins(24,20,24,24);
    outer->setSpacing(12);
    outer->addWidget(FluentUI::title(tr("CAN 接收"),"page",this));
    auto *controls=FluentUI::card(tr("运行状态"),this);
    auto *actions=new QHBoxLayout;
    for(auto *w : {static_cast<QWidget *>(ui->label_status),static_cast<QWidget *>(ui->label_CANtoUDP),
                   static_cast<QWidget *>(ui->pushButton_startMonitor),static_cast<QWidget *>(ui->pushButton_stopMonitor)}) {
        actions->addWidget(w);
        w->show();
    }
    actions->addStretch();
    controls->addLayout(actions);
    const auto addGroup=[this,controls](const QString &heading,
                                     std::initializer_list<std::pair<QString,QLabel *>> fields){
        controls->addWidget(FluentUI::title(heading,"section",this));
        for (const auto &entry : fields) {
            auto *row = new QFrame;
            row->setProperty("canStatusRow",true);
            auto *line = new QHBoxLayout(row);
            line->setContentsMargins(0,4,6,4);
            line->setSpacing(12);
            auto *caption = new QLabel(entry.first,row);
            caption->setMinimumWidth(118);
            caption->setWordWrap(true);
            line->addWidget(caption);
            auto *value=entry.second;
            value->setMinimumSize(0,0);
            value->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            value->setWordWrap(true);
            line->addWidget(value,1);
            value->show();
            controls->addWidget(row);
        }
    };
    addGroup(tr("通信信息"),{
        {tr("来源 IP"),ui->lblSourceIP},
        {tr("生命信号"),ui->label_lifesignal},
        {tr("软件版本"),ui->lblSwVersion},
    });
    addGroup(tr("报警与设备"),{
        {tr("系统报警 1"),ui->lblSysAlarmState1},
        {tr("系统报警 2"),ui->lblSysAlarmState2},
        {tr("电磁阀"),ui->lblValveStartedCommon},
        {tr("探测器离线"),ui->lblProbeOfflineCommon},
        {tr("灭火剂泄漏"),ui->lblAgentLeak},
    });
    addGroup(tr("传感器故障"),{
        {tr("温度传感器"),ui->lblTempSensorFaultCommon},
        {tr("CO 传感器"),ui->lblCoSensorFaultCommon},
        {tr("烟雾传感器"),ui->lblSmokeSensorFaultCommon},
    });
    outer->addWidget(controls->parentWidget());

    auto *detectors=FluentUI::card(tr("探测器数据"),this);
    auto *grid=new QGridLayout;
    const QStringList headers={tr("编号"),tr("温度 (℃)"),tr("CO (ppm)"),tr("火警"),tr("离线"),tr("温度故障"),tr("烟雾故障"),tr("CO 故障")};
    const QStringList prefixes={QStringLiteral("lblTemp_"),QStringLiteral("lblCO_"),
        QStringLiteral("lblProbeFire_"),QStringLiteral("lblProbeOffline_"),
        QStringLiteral("lblProbeTempFault_"),QStringLiteral("lblProbeSmokeFault_"),
        QStringLiteral("lblProbeCoFault_")};
    for(int i=0;i<headers.size();++i){
        auto *label=new QLabel(headers.at(i));
        label->setProperty("detectorHeading",true);
        label->setWordWrap(true);
        grid->addWidget(label,0,i);
        grid->setColumnStretch(i,i>0 ? 1 : 0);
    }
    for(int n=1;n<=8;++n){
        grid->addWidget(new QLabel(QStringLiteral("%1").arg(n,2,10,QLatin1Char('0'))),n,0);
        for(int i=0;i<prefixes.size();++i){
            auto *label=findChild<QLabel *>(prefixes.at(i)+QString::number(n));
            if(!label) continue;
            label->setMinimumSize(0,0);
            label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
            label->setWordWrap(true);
            grid->addWidget(label,n,i+1);
            label->show();
        }
    }
    detectors->addLayout(grid);
    outer->addWidget(detectors->parentWidget());
    outer->addStretch();

    ui->lblDiverterValve->setVisible(false);
    ui->label_4->setVisible(false);
    ui->lblBmsOffline->setVisible(false);
    ui->label_11->setVisible(false);

    ui->pushButton_startMonitor->setText(tr("开始监听"));
    ui->pushButton_startMonitor->setProperty("primary", true);
    ui->pushButton_stopMonitor->setText(tr("停止监听"));

    StyleHelper::setLabelTextColor(ui->label_status, tr("■ 尚未开始监控"), QStringLiteral("gray"));

    StyleHelper::setLabelTextColor(ui->label_CANtoUDP, tr("■ 等待数据"), QStringLiteral("gray"));
    syncMonitorButtons();
    initCanStatusUi();
}

void canreceiverwidget::syncMonitorButtons()
{
    ui->pushButton_startMonitor->setEnabled(!m_monitoring);
    ui->pushButton_stopMonitor->setEnabled(m_monitoring);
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

    StyleHelper::setLabelTextColor(ui->label_CANtoUDP,
                                   m_monitoring ? tr("■ 等待 CAN 数据") : tr("■ 未监控"),
                                   QStringLiteral("gray"));
}

void canreceiverwidget::updateUi(const CanMonitorSnapshot &snapshot)
{
    const CanProbePacket &pkt = snapshot.packet;
    const QString &senderIp = snapshot.sourceIp;
    const bool commonConfirmed = snapshot.commonConfirmed;
    const QString pending = snapshot.allReceived() ? tr("待一致") : tr("未收齐");
    auto showCommon = [&](QLabel *label, QString text, QString color, bool isAlarm) {
        if (!commonConfirmed) {
            if (isAlarm) {
                text = tr("%1（%2）").arg(text, pending);
            } else {
                text = pending;
                color = QStringLiteral("orange");
            }
        }
        StyleHelper::setLabelTextColor(label, text, color);
    };
    //固定为白色（用 QString 显式指定颜色版本）
    StyleHelper::setLabelTextColor(ui->lblSwVersion,
                                   QString::number(pkt.swVersion, 'f', 1),
                                   QString("white"));
    StyleHelper::setLabelTextColor(ui->label_lifesignal,
                                   QString::number(pkt.heartbeat), QStringLiteral("white"));

    for (int i = 0; i < 8; ++i) {
        auto lblT = findChild<QLabel*>(QString("lblTemp_%1").arg(i+1));
        auto lblC = findChild<QLabel*>(QString("lblCO_%1").arg(i+1));
        // Offline packets may carry cached samples. Preserve the reported
        // alarm and fault bits below, but do not present those samples as live.
        if (!snapshot.hasProbe(i) || pkt.probeOffline[i]) {
            StyleHelper::setLabelTextColor(lblT, tr("——"), QStringLiteral("gray"));
            StyleHelper::setLabelTextColor(lblC, tr("——"), QStringLiteral("gray"));
            continue;
        }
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
    else if (pkt.sysAlarmState1 == 1) { txtS1 = "▲ 火警"; colorS1 = "red";   }
    showCommon(ui->lblSysAlarmState1, txtS1, colorS1, pkt.sysAlarmState1 == 1);

    //系统报警状态2（Byte2 bit7-6）
    QString txtS2 = "——", colorS2 = "gray";
    if (pkt.sysAlarmState2 == 0) { txtS2 = "正常";          colorS2 = "white"; }
    else if (pkt.sysAlarmState2 == 1) { txtS2 = "▲ 1级火警"; colorS2 = "red";   }
    else if (pkt.sysAlarmState2 == 2) { txtS2 = "▲ 2级火警"; colorS2 = "red";   }
    showCommon(ui->lblSysAlarmState2, txtS2, colorS2,
               pkt.sysAlarmState2 == 1 || pkt.sysAlarmState2 == 2);

    // 0白 / 1红 / 其他灰
    auto setFlag01Gray = [&](QLabel* lbl, bool val, const QString& txt0, const QString& txt1){
        QString color = "gray", txt = "——";
        if (!val) { color = "white"; txt = txt0; }
        else { color = "red"; txt = QStringLiteral("▲ ") + txt1; }
        showCommon(lbl, txt, color, val);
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
        else { txt = "▲ 故障"; color = "red"; }
        showCommon(lbl, txt, color, fault);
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
        else { txt = QStringLiteral("▲ ") + txt1; color = "red"; }
        StyleHelper::setLabelTextColor(lbl, txt, QString(color));
    };

    for (int i = 0; i < 8; ++i) {
        if (!snapshot.hasProbe(i)) {
            for (const auto *prefix : {"lblProbeFire_", "lblProbeTempFault_", "lblProbeCoFault_", "lblProbeSmokeFault_"})
                StyleHelper::setLabelTextColor(findChild<QLabel *>(QLatin1String(prefix) + QString::number(i + 1)),
                                               tr("——"), QStringLiteral("gray"));
            const bool timedOut = snapshot.isProbeExpired(i);
            StyleHelper::setLabelTextColor(findChild<QLabel *>(QStringLiteral("lblProbeOffline_%1").arg(i + 1)),
                                           timedOut ? tr("超时") : tr("未收到"),
                                           timedOut ? QStringLiteral("orange") : QStringLiteral("gray"));
            continue;
        }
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
        StyleHelper::setLabelTextColor(ui->label_CANtoUDP,
                                       commonConfirmed ? tr("● 已接收 CAN 数据") : tr("▲ 已接收，公共状态%1").arg(pending),
                                       commonConfirmed ? QStringLiteral("green") : QStringLiteral("orange"));
    }
}

void canreceiverwidget::on_pushButton_startMonitor_clicked()
{
    if (m_monitoring) return;

    m_monitoring = m_controller.startCanMonitoring();
    initCanStatusUi();
    syncMonitorButtons();
    if (!m_monitoring) {
        StyleHelper::setLabelTextColor(ui->label_status, tr("▲ 监听启动失败，请检查端口后重试"), QStringLiteral("red"));
        StyleHelper::setLabelTextColor(ui->label_CANtoUDP, tr("■ 未监听"), QStringLiteral("gray"));
        return;
    }

    StyleHelper::setLabelTextColor(ui->label_status, tr("● 监听中"), QStringLiteral("green"));
}

void canreceiverwidget::on_pushButton_stopMonitor_clicked()
{
    if (!m_monitoring) return;
    m_controller.stopCanMonitoring();

    m_monitoring = false;
    initCanStatusUi();
    syncMonitorButtons();
    StyleHelper::setLabelTextColor(ui->label_status, tr("■ 已停止监控"), QStringLiteral("gray"));
}

void canreceiverwidget::onCanListenError(const QString &reason)
{
    Q_UNUSED(reason)
    m_monitoring = false;
    initCanStatusUi();
    syncMonitorButtons();
    StyleHelper::setLabelTextColor(ui->label_status, tr("▲ 监听异常，请检查网络或端口后重试"), QStringLiteral("red"));
    StyleHelper::setLabelTextColor(ui->label_CANtoUDP, tr("■ 未监听"), QStringLiteral("gray"));
}
