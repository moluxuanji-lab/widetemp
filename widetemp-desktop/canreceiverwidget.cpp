#include <QGridLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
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
    auto *actions=new QBoxLayout(QBoxLayout::LeftToRight);
    auto *indicators=new QBoxLayout(QBoxLayout::LeftToRight);
    auto *commands=new QBoxLayout(QBoxLayout::LeftToRight);
    actions->addLayout(indicators);
    actions->addLayout(commands);
    for(auto *w : {static_cast<QWidget *>(ui->label_status),static_cast<QWidget *>(ui->label_CANtoUDP),
                   static_cast<QWidget *>(ui->pushButton_startMonitor),static_cast<QWidget *>(ui->pushButton_stopMonitor)}) {
        if (auto *label=qobject_cast<QLabel *>(w)) {
            label->setMinimumWidth(0);
            label->setWordWrap(true);
            indicators->addWidget(label);
        } else commands->addWidget(w);
        w->show();
    }
    commands->addStretch();
    controls->addLayout(actions);
    auto *groups=new QBoxLayout(QBoxLayout::LeftToRight);
    groups->setSpacing(16);
    controls->addLayout(groups);
    QList<QBoxLayout *> statusRows;
    const auto addGroup=[this,groups,&statusRows](const QString &heading,
                                     std::initializer_list<std::pair<QString,QLabel *>> fields){
        auto *group=new QVBoxLayout;
        groups->addLayout(group,1);
        group->addWidget(FluentUI::title(heading,"section",this));
        for (const auto &entry : fields) {
            auto *row = new QFrame;
            row->setProperty("canStatusRow",true);
            auto *line = new QBoxLayout(QBoxLayout::LeftToRight,row);
            statusRows.append(line);
            line->setContentsMargins(0,4,6,4);
            line->setSpacing(12);
            auto *caption = new QLabel(entry.first,row);
            caption->setFixedWidth(qMax(96, caption->fontMetrics().horizontalAdvance(tr("温度传感器"))+8));
            caption->setWordWrap(true);
            line->addWidget(caption);
            auto *value=entry.second;
            value->setMinimumSize(0,0);
            value->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            value->setWordWrap(true);
            line->addWidget(value,1);
            value->show();
            group->addWidget(row);
        }
        group->addStretch();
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
    // A second, page-level horizontal scrollbar would also move the pinned IDs.
    new FluentUI::ResizeObserver(this, [=] {
        groups->setDirection(width()>=840 ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        actions->setDirection(width()>=600 ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        const bool narrow = width()<320;
        const auto flow = narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        commands->setDirection(flow);
        indicators->setDirection(flow);
        for (auto *line : statusRows) {
            line->setDirection(flow);
            line->setSpacing(narrow ? 2 : 12);
        }
        const int edge = narrow ? 4 : 24;
        outer->setContentsMargins(edge,20,edge,edge);
        const int inset = narrow ? 4 : 16;
        for (auto *layout : {controls,detectors})
            layout->setContentsMargins(inset,16,inset,16);
    });

    constexpr int gap = 3;
    constexpr int columnCount = 7;
    const int rowHeight = qMax(28, fontMetrics().height()+8);
    const int headerHeight = qMax(30, fontMetrics().height()+12);
    const QStringList headers={tr("温度 (℃)"),tr("CO (ppm)"),tr("火警"),tr("离线"),tr("温度故障"),tr("烟雾故障"),tr("CO 故障")};
    const QStringList prefixes={QStringLiteral("lblTemp_"),QStringLiteral("lblCO_"),
        QStringLiteral("lblProbeFire_"),QStringLiteral("lblProbeOffline_"),
        QStringLiteral("lblProbeTempFault_"),QStringLiteral("lblProbeSmokeFault_"),
        QStringLiteral("lblProbeCoFault_")};

    // Keep row IDs outside the scrolling column viewport. Column widths and
    // viewport width are recomputed so only whole columns are shown at a stop.
    // Twelve pixels per side keeps headings readable without forcing an
    // unnecessary scroll stop at the normal 1200px desktop width.
    int minimumColumnWidth=78;
    for (const auto &heading : headers)
        minimumColumnWidth=qMax(minimumColumnWidth, fontMetrics().horizontalAdvance(heading)+24);
    const int numberWidth=qMax(42, fontMetrics().horizontalAdvance(tr("编号"))+18);
    auto *readings = new QHBoxLayout;
    readings->setSpacing(4);
    auto *numbersWidget = new QWidget(this);
    numbersWidget->setObjectName(QStringLiteral("canNumberColumn"));
    numbersWidget->setFixedWidth(numberWidth);
    auto *numbers = new QVBoxLayout(numbersWidget);
    numbers->setContentsMargins(0,0,0,0);
    numbers->setSpacing(gap);
    readings->addWidget(numbersWidget);
    auto *numberHeader = new QLabel(tr("编号"), numbersWidget);
    numberHeader->setObjectName(QStringLiteral("canColumnNumberHeading"));
    numberHeader->setProperty("detectorHeading",true);
    numberHeader->setAlignment(Qt::AlignCenter);
    numberHeader->setFixedSize(numberWidth, headerHeight);
    numbers->addWidget(numberHeader);

    auto *table=new QWidget;
    table->setObjectName(QStringLiteral("canTable"));
    table->setAttribute(Qt::WA_StyledBackground);
    auto *grid=new QGridLayout(table);
    grid->setContentsMargins(0,0,0,0);
    grid->setHorizontalSpacing(gap);
    grid->setVerticalSpacing(gap);
    QVector<QLabel *> headingCells;
    QVector<QLabel *> valueCells;
    headingCells.reserve(columnCount);
    valueCells.reserve(columnCount*8);
    for(int i=0;i<headers.size();++i){
        auto *label=new QLabel(headers.at(i),table);
        label->setObjectName(QStringLiteral("canColumnHeading%1").arg(i));
        label->setProperty("detectorHeading",true);
        label->setFixedHeight(headerHeight);
        grid->addWidget(label,0,i);
        headingCells.append(label);
    }
    for(int n=1;n<=8;++n){
        auto *number = new QLabel(QStringLiteral("%1").arg(n,2,10,QLatin1Char('0')), numbersWidget);
        number->setObjectName(QStringLiteral("canRowNumber%1").arg(n));
        number->setAlignment(Qt::AlignCenter);
        number->setFixedSize(numberWidth, rowHeight);
        number->setProperty("detectorRow",true);
        numbers->addWidget(number);
        for(int i=0;i<prefixes.size();++i){
            auto *label=findChild<QLabel *>(prefixes.at(i)+QString::number(n));
            if(!label) continue;
            label->setMinimumSize(0,0);
            label->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
            label->setFixedHeight(rowHeight);
            label->setProperty("detectorRow", true);
            label->setAccessibleDescription(tr("探测器 %1，%2").arg(number->text(), headers.at(i)));
            grid->addWidget(label,n,i);
            valueCells.append(label);
            label->show();
        }
    }
    numbers->addStretch();
    const int tableHeight=headerHeight + 8*(rowHeight+gap);
    table->setFixedHeight(tableHeight);
    table->setFixedWidth(columnCount*minimumColumnWidth+(columnCount-1)*gap);

    auto *tableView=new QScrollArea;
    tableView->setObjectName(QStringLiteral("canReadings"));
    tableView->setAccessibleName(tr("探测器数据"));
    tableView->setFrameShape(QFrame::NoFrame);
    tableView->setWidgetResizable(false);
    tableView->setAlignment(Qt::AlignLeft|Qt::AlignTop);
    tableView->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    tableView->setWidget(table);
    tableView->setFocusPolicy(Qt::StrongFocus);
    tableView->setAccessibleDescription(tr("用左右方向键按完整列浏览，编号列固定。"));
    const int scrollbarHeight=qMax(10, tableView->horizontalScrollBar()->sizeHint().height());
    const int tableTotalHeight=tableHeight+scrollbarHeight+4;
    tableView->setFixedHeight(tableTotalHeight);
    tableView->setFixedWidth(columnCount*minimumColumnWidth+(columnCount-1)*gap);

    auto *tableHost = new QWidget(this);
    tableHost->setObjectName(QStringLiteral("canTableHost"));
    tableHost->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    tableHost->setFixedHeight(tableTotalHeight);
    auto *hostLayout = new QHBoxLayout(tableHost);
    hostLayout->setContentsMargins(0,0,0,0);
    hostLayout->setSpacing(0);
    hostLayout->addWidget(tableView,0,Qt::AlignLeft|Qt::AlignTop);
    hostLayout->addStretch(1);
    readings->addWidget(tableHost,1);

    const auto updateColumns = [=] {
        const int available = tableHost->width();
        if (available<=0) return;
        auto *bar = tableView->horizontalScrollBar();
        const int previousStride = tableView->property("columnStride").toInt();
        const int requestedIndex = previousStride>0
            ? qRound(double(bar->value())/previousStride) : 0;
        const int visible = qBound(1, (available+gap)/(minimumColumnWidth+gap), columnCount);
        const int columnWidth = qMax(1, (available-(visible-1)*gap)/visible);
        const int span = visible*columnWidth+(visible-1)*gap;
        const int stride = columnWidth+gap;
        tableView->setProperty("columnStride",stride);
        tableView->setProperty("visibleColumns",visible);
        table->setFixedWidth(columnCount*columnWidth+(columnCount-1)*gap);
        for (auto *label : headingCells) label->setFixedWidth(columnWidth);
        for (auto *label : valueCells) label->setFixedWidth(columnWidth);
        tableView->setFixedWidth(span);
        bar->setSingleStep(stride);
        bar->setPageStep(span);
        const int index=qBound(0,requestedIndex,columnCount-visible);
        const int maximum=(columnCount-visible)*stride;
        bar->setRange(0,maximum);
        bar->setValue(qBound(0,index*stride,maximum));
    };
    const auto snapColumns = [table,tableView] {
        auto *bar=tableView->horizontalScrollBar();
        const int stride=tableView->property("columnStride").toInt();
        if (stride<=0) return;
        const int value=qBound(0,qRound(double(bar->value())/stride)*stride,bar->maximum());
        if (bar->value()!=value) bar->setValue(value);
    };
    connect(tableView->horizontalScrollBar(),&QScrollBar::sliderReleased,table,[=]{ snapColumns(); });
    connect(tableView->horizontalScrollBar(),&QScrollBar::valueChanged,table,[=](int) {
        if (!tableView->horizontalScrollBar()->isSliderDown()) snapColumns();
    });
    new FluentUI::ResizeObserver(tableHost,[=]{ updateColumns(); });
    updateColumns();

    detectors->addLayout(readings);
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
    StyleHelper::setLabelTextColor(ui->label_status, tr("▲ 监听异常，请检查网络和端口再试"), QStringLiteral("red"));
    StyleHelper::setLabelTextColor(ui->label_CANtoUDP, tr("■ 未监听"), QStringLiteral("gray"));
}
