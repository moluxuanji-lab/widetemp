#include "mainwindow.h"
#include "devicemodel.h"
#include "ui_mainwindow.h"
#include "maincontroller.h"
#include "configmanager.h"
#include "stylehelper.h"
#include "canreceiverwidget.h"
#include "cansenderwidget.h"
#include "firecontrolwidget.h"
#include "firecontrolsender.h"
#include "tftpclientwidget.h"
#include "etherconfigwidget.h"
#include "modbusuptimewidget.h"
#include "deviceconfigdraftwidget.h"
#include "historywidget.h"
#include <QTimer>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QListWidget>
#include <QLineEdit>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabBar>
#include <QStyle>
#include <QToolButton>
#include <QStyleHints>
#include "fluentui.h"
#include "localpreferences.h"
#include "maintenanceendpoint.h"
#include "detectorreadoutstyle.h"
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStatusBar>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    // 创建主控制器
    m_controller = new MainController(this);

    StyleHelper::setLabelTextColor(ui->lblStatus, tr("系统未启动"), QStringLiteral("red"));

    StyleHelper::setLabelTextColor(ui->lblStatus_2, tr("等待数据"), QStringLiteral("gray"));



    m_heartbeatTimer.setInterval(1000);
    connect(&m_heartbeatTimer, &QTimer::timeout, this, [this]{
        bool alive = (m_heartbeatCounter > 0);
        // “心跳次数”的文本保持原有逻辑
        ui->lblHeartbeat->setText(QString::number(m_totalHeartbeat));
        // 使用通用样式接口：alive 为真 -> 白色，假 -> 红色
        StyleHelper::setLabelTextColor(ui->lblHeartbeat, ui->lblHeartbeat->text(), !alive);
        m_heartbeatCounter = 0;
    });
    // 状态信号
    connect(m_controller, &MainController::signalStatusChanged,
            this, &MainWindow::updateStatus);

    // 按钮槽
    connect(ui->btnStart, &QPushButton::clicked,
            this, &MainWindow::on_btnStart_clicked);
    connect(ui->btnStop, &QPushButton::clicked,
            this, &MainWindow::on_btnStop_clicked);
    connect(m_controller, &MainController::signalDeviceStatusUpdate,
            this, &MainWindow::updateDeviceStatus);

    connect(m_controller->healthMonitor(), &DeviceHealthMonitor::signalDeviceOffline,
            this, [this](const QString& name){
                Q_UNUSED(name)
                StyleHelper::setLabelTextColor(ui->lblStatus_2, tr("离线"), QStringLiteral("red"));
                    resetDeviceStatusUi();
            });

    connect(m_controller->healthMonitor(), &DeviceHealthMonitor::signalDeviceOnline,
            this, [this](const QString& name){
                Q_UNUSED(name)
                StyleHelper::setLabelTextColor(ui->lblStatus_2, tr("在线"), QStringLiteral("green"));
            });
    initStatusLabels();

    // mainwindow.cpp
    auto canRxWidget = new canreceiverwidget(this);
    canRxWidget->setController(m_controller);
    connect(m_controller->m_canReceiver,
            &CanReceiver::signalUpdateCanUi,
            canRxWidget,
            &canreceiverwidget::updateUi);
    connect(m_controller->m_canReceiver,
            &CanReceiver::signalCanHeartbeat,
            canRxWidget,
            &canreceiverwidget::updateHeartbeat);
    connect(m_controller->m_canReceiver, &CanReceiver::signalCanCommonPending,
            canRxWidget, &canreceiverwidget::showCommonPending);

    connect(m_controller->m_canReceiver, &CanReceiver::signalCanOffline,
            canRxWidget, &canreceiverwidget::initCanStatusUi);

    connect(m_controller->m_canReceiver, &CanReceiver::signalCanOnline,
            this, [canRxWidget](){
            });
    auto canTxWidget = new cansenderwidget(this);
    canTxWidget->setSender(m_controller->m_canSender);
    ui->tabWidget->insertTab(1, canRxWidget, "CAN接收");
    ui->tabWidget->insertTab(2, canTxWidget, "CAN发送");

    auto fireWidget = new firecontrolwidget(this);
    auto fireSender = new FireControlSender(m_controller->networkManager(), fireWidget);
    fireWidget->setSender(fireSender);
    ui->tabWidget->insertTab(3,fireWidget, "灭火控制/复位");

    auto *maintenance=new QStackedWidget(this);
    maintenance->setObjectName(QStringLiteral("maintenanceStack"));
    maintenance->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
    ui->tabWidget->insertTab(4,maintenance,tr("维护"));

    auto etherPage = new etherconfigwidget(this);
    ui->tabWidget->insertTab(5, etherPage, tr("控制器配置"));
    //QTimer::singleShot(0, etherPage, &etherconfigwidget::startAutoOnAppStart);

    auto *history = new HistoryWidget(this);
    auto *modbus = new ModbusUptimeWidget(this);
    ui->tabWidget->addTab(history, tr("历史记录"));
    connect(modbus, &ModbusUptimeWidget::detectorSnapshotReceived,
            history, &HistoryWidget::recordDetectorSnapshot);
    connect(modbus, &ModbusUptimeWidget::detectorStreamInterrupted,
            history, &HistoryWidget::recordDetectorGap);
    auto *menu=new QWidget(maintenance);
    menu->setObjectName(QStringLiteral("maintenanceMenu"));
    auto *menuLayout=new QVBoxLayout(menu);
    menuLayout->setContentsMargins(24,20,24,24);
    menuLayout->setSpacing(8);
    menuLayout->addWidget(FluentUI::title(tr("维护"),"page",menu));
    auto *list=new QWidget(menu);
    list->setMaximumWidth(680);
    auto *rows=new QVBoxLayout(list);
    rows->setContentsMargins(0,0,0,0);
    rows->setSpacing(8);
    auto *rowLine=new QHBoxLayout;
    rowLine->setContentsMargins(0,0,0,0);
    rowLine->addWidget(list,1);
    rowLine->addStretch(0);
    menuLayout->addLayout(rowLine);
    menuLayout->addStretch();
    maintenance->addWidget(menu);
    const auto addTool=[=](const QString &label,const QString &hint,const QString &id,int iconId,QWidget *tool) {
        auto *panel=new QWidget(maintenance);
        panel->setObjectName(id+QStringLiteral("Page"));
        auto *layout=new QVBoxLayout(panel);
        layout->setContentsMargins(0,0,0,0);
        layout->setSpacing(0);
        auto *bar=new QWidget(panel);
        auto *barLayout=new QHBoxLayout(bar);
        barLayout->setContentsMargins(24,12,24,0);
        auto *back=new QPushButton(tr("‹ 返回维护"),bar);
        back->setObjectName(id+QStringLiteral("Back"));
        back->setAccessibleName(tr("返回维护菜单"));
        barLayout->addWidget(back);
        barLayout->addStretch();
        layout->addWidget(bar);
        layout->addWidget(tool,1);
        maintenance->addWidget(panel);
        auto *button=new QPushButton(list);
        button->setObjectName(id+QStringLiteral("Entry"));
        button->setAccessibleName(label);
        button->setAccessibleDescription(hint);
        button->setToolTip(hint);
        button->setProperty("maintenanceEntry",true);
        auto *row=new QHBoxLayout(button);
        row->setContentsMargins(12,4,12,4);
        row->setSpacing(12);
        auto *icon=new QLabel(button);
        icon->setObjectName(id+QStringLiteral("Icon"));
        icon->setProperty("maintenanceIcon",iconId);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents);
        icon->setPixmap(FluentUI::pageIcon(iconId,qApp->palette().color(QPalette::Highlight)).pixmap(18,18));
        row->addWidget(icon);
        auto *name=new QLabel(label,button);
        name->setAttribute(Qt::WA_TransparentForMouseEvents);
        name->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        row->addWidget(name,1);
        auto *arrow=new QLabel(QStringLiteral("›"),button);
        arrow->setAttribute(Qt::WA_TransparentForMouseEvents);
        arrow->setProperty("tone","muted");
        row->addWidget(arrow);
        rows->addWidget(button);
        connect(button,&QPushButton::clicked,panel,[=]{ maintenance->setCurrentWidget(panel); back->setFocus(); });
        connect(back,&QPushButton::clicked,menu,[=]{ maintenance->setCurrentWidget(menu); button->setFocus(); });
    };
    addTool(tr("Modbus"),tr("查看运行状态、版本及探测器"),QStringLiteral("maintenanceModbus"),7,modbus);
    auto *files=new QScrollArea;
    files->setFrameShape(QFrame::NoFrame);
    files->setWidgetResizable(true);
    files->setWidget(new TftpClientWidget);
    addTool(tr("文件传输"),tr("程序上传、日志下载"),QStringLiteral("maintenanceFiles"),4,files);
    ui->tabWidget->addTab(new DeviceConfigDraftWidget(this), tr("设备配置"));

    setWindowTitle(tr("宽温灭火上位机"));
    ui->centralwidget->setObjectName(QStringLiteral("workbench"));
    ui->tabWidget->setObjectName(QStringLiteral("workbenchPages"));
    // The hidden tabs must not intercept keyboard navigation between the rail and page.
    ui->tabWidget->setFocusPolicy(Qt::NoFocus);
    ui->tabWidget->tabBar()->setFocusPolicy(Qt::NoFocus);
    ui->tabWidget->tabBar()->hide();

    // Reuse the original readout objects so telemetry and signals are unchanged.
    auto *overview = new QWidget;
    auto *contents = new QVBoxLayout(overview);
    contents->setContentsMargins(24,20,24,24);
    contents->setSpacing(12);
    contents->addWidget(FluentUI::title(tr("控制器"),"page",overview));

    auto *live = FluentUI::card(tr("运行概览"),overview);
    auto *liveLine = new QHBoxLayout;
    ui->btnStart->setProperty("primary",true);
    liveLine->addWidget(ui->lblStatus);
    liveLine->addWidget(ui->lblStatus_2);
    liveLine->addStretch(1);
    liveLine->addWidget(ui->btnStart);
    liveLine->addWidget(ui->btnStop);
    live->addLayout(liveLine);
    auto *fields = new QGridLayout;
    const auto appendField = [this](QGridLayout *grid, int index, int columns,
                                    const QString &label, QLabel *value) {
        const int row=index/columns, col=(index%columns)*2;
        auto *caption=new QLabel(label);
        caption->setWordWrap(true);
        caption->setProperty("typeRole","bodyQuiet");
        grid->addWidget(caption,row,col);
        grid->addWidget(value,row,col+1);
        grid->setColumnStretch(col+1,1);
    };
    appendField(fields,0,2,tr("心跳"),ui->lblHeartbeat);
    appendField(fields,1,2,tr("源 IP"),ui->lblDeviceIP);
    appendField(fields,2,2,tr("电池柜编号"),ui->lblBatteryNo);
    appendField(fields,3,2,tr("软件版本"),ui->lblVersion);
    live->addLayout(fields);
    contents->addWidget(live->parentWidget());

    auto *alerts = FluentUI::card(tr("报警与故障"),overview);
    auto *alertGrid = new QGridLayout;
    appendField(alertGrid,0,2,tr("超温一级"),ui->lblAlarmLevel1);
    appendField(alertGrid,1,2,tr("超温二级"),ui->lblAlarmLevel2);
    appendField(alertGrid,2,2,tr("BMS 通信"),ui->lblBmsTimeout);
    appendField(alertGrid,3,2,tr("存储"),ui->lblStorageFault);
    appendField(alertGrid,4,2,tr("总线短路"),ui->lblBusShort);
    appendField(alertGrid,5,2,tr("总线开路"),ui->lblBusOpen);
    appendField(alertGrid,6,2,tr("压力异常"),ui->lblTankPressureAbnormal);
    appendField(alertGrid,7,2,tr("喷放异常"),ui->lblSprayStateFault);
    appendField(alertGrid,8,2,tr("电磁阀启动"),ui->lblValveStarted);
    appendField(alertGrid,9,2,tr("灭火剂喷放"),ui->lblAgentSprayed);
    alerts->addLayout(alertGrid);
    contents->addWidget(alerts->parentWidget());

    auto *detectors = FluentUI::card(tr("探测器数据"),overview);
    auto *table = new QGridLayout;
    table->setHorizontalSpacing(10);
    table->setVerticalSpacing(3);
    const QStringList headers={tr("编号"),tr("状态"),tr("类型"),tr("探测器"),tr("BMS °C"),tr("烟雾"),tr("CO")};
    const std::array<int,DetectorReadoutStyle::Count> fieldColumns{3,5,6};
    std::array<QLabel *,DetectorReadoutStyle::Count> detectorHeadings{};
    for(int i=0;i<headers.size();++i) {
        auto *label = new QLabel(headers.at(i));
        label->setTextFormat(Qt::PlainText);
        for (int metric=0;metric<DetectorReadoutStyle::Count;++metric)
            if (i==fieldColumns[metric])
                detectorHeadings[metric]=label;
        label->setProperty("detectorHeading",true);
        label->setWordWrap(true);
        table->addWidget(label,0,i);
        table->setColumnStretch(i,i==0 ? 0 : 1);
    }
    const auto applyUnits=[=](const DetectorReadoutStyle::Units &units) {
        namespace Style=DetectorReadoutStyle;
        for (int i=0;i<Style::Count;++i) {
            const auto metric=static_cast<Style::Metric>(i);
            detectorHeadings[i]->setText(tr("%1（%2）").arg(headers[fieldColumns[i]],Style::label(metric,units[i])));
            detectorHeadings[i]->setToolTip(tr("仅改显示标签；原始单位 %1").arg(Style::native(metric)));
        }
        modbus->setReadoutUnits(units);
    };
    applyUnits(DetectorReadoutStyle::saved());
    const QStringList prefixes={QStringLiteral("lblProbeStatus_"),QStringLiteral("lblProbeType_"),
        QStringLiteral("label_temp_"),QStringLiteral("label_BMStemp_"),
        QStringLiteral("label_smoke_"),QStringLiteral("label_COlevel_")};
    QVector<QList<QWidget *>> detectorRows;
    for (int number=1;number<=32;++number) {
        QList<QWidget *> cells;
        auto *index=new QLabel(QStringLiteral("%1").arg(number,2,10,QLatin1Char('0')));
        index->setObjectName(QStringLiteral("controllerDetectorRow%1").arg(number));
        index->setProperty("detectorRow",true);
        index->setContentsMargins(5,4,0,4);
        table->addWidget(index,number,0);
        cells<<index;
        for(int i=0;i<prefixes.size();++i) {
            auto *label=findChild<QLabel *>(prefixes.at(i)+QString::number(number));
            Q_ASSERT(label);
            if (!label) continue;
            label->setProperty("detectorRow",true);
            label->setMinimumSize(0,0);
            label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
            label->setWordWrap(true);
            label->setContentsMargins(5,4,0,4);
            table->addWidget(label,number,i+1);
            cells<<label;
        }
        detectorRows<<cells;
    }
    detectors->addLayout(table);
    contents->addWidget(detectors->parentWidget());
    contents->addStretch();
    ui->scrollArea->setFrameShape(QFrame::NoFrame);
    ui->scrollArea->setWidgetResizable(true);
    ui->scrollArea->setSizeAdjustPolicy(QAbstractScrollArea::AdjustIgnored);
    // Keep the unused Designer widgets owned but out of the focus chain.
    if (auto *legacyContents=ui->scrollArea->takeWidget()) {
        legacyContents->hide();
        legacyContents->setParent(overview);
    }
    ui->scrollArea->setWidget(overview);
    const auto applyCount=[detectorRows](int count) {
        for(int i=0;i<detectorRows.size();++i)
            for(auto *cell : detectorRows.at(i))
                cell->setVisible(i<count);
    };
    applyCount(modbus->displayCount());

    auto *settingsPage = new QWidget;
    settingsPage->setMaximumWidth(1080);
    auto *settings = new QVBoxLayout(settingsPage);
    settings->setContentsMargins(24,20,24,24);
    settings->setSpacing(12);
    settings->addWidget(FluentUI::title(tr("上位机设置"),"page",settingsPage));
    settings->addWidget(FluentUI::title(tr("这些设置只保存在本机，不会写入控制器。"),"bodyQuiet",settingsPage));
    auto *appearance=FluentUI::card(tr("外观"),settingsPage);
    auto *theme=new QComboBox;
    theme->setObjectName(QStringLiteral("workbenchTheme"));
    theme->addItems({tr("浅色"),tr("深色"),tr("跟随系统")});
    theme->setMinimumWidth(120);
    theme->setCurrentIndex(FluentUI::choice());
    auto *themeRow=new QHBoxLayout;
    auto *themeLabel=new QLabel(tr("应用主题"),settingsPage);
    themeLabel->setBuddy(theme);
    themeRow->addWidget(themeLabel);
    themeRow->addStretch();
    themeRow->addWidget(theme);
    appearance->addLayout(themeRow);
    settings->addWidget(appearance->parentWidget());
    auto *display=FluentUI::card(tr("探测器显示"),settingsPage);
    auto *count=new QSpinBox;
    count->setObjectName(QStringLiteral("modbusDetectorDisplayCount"));
    count->setRange(1,32);
    count->setValue(modbus->displayCount());
    auto *countRow=new QHBoxLayout;
    auto *countLabel=new QLabel(tr("本机显示数量"),settingsPage);
    countRow->addWidget(countLabel);
    countRow->addStretch();
    auto *countBox=FluentUI::numberBox(count,tr("减少探测器显示数量"),tr("增加探测器显示数量"),
                                        QStringLiteral("detectorDisplay"));
    countLabel->setBuddy(countBox->focusProxy());
    countBox->focusProxy()->setAccessibleName(countLabel->text());
    countBox->setMaximumWidth(160);
    countRow->addWidget(countBox);
    display->addLayout(countRow);
    auto *countSummary=FluentUI::title(QString(),"bodyQuiet",settingsPage);
    countSummary->setObjectName(QStringLiteral("detectorDisplaySummary"));
    const auto describeCount=[this,countSummary](int value){
        const int cards=qMin(value,DetectorTelemetry::MaxDetectors);
        countSummary->setText(tr("控制器显示 %1 行，Modbus 维护显示 %2 个（协议最多 %3 个）。")
                              .arg(value).arg(cards).arg(DetectorTelemetry::MaxDetectors));
    };
    describeCount(count->value());
    display->addWidget(countSummary);
    settings->addWidget(display->parentWidget());
    namespace Readout=DetectorReadoutStyle;
    auto *unitCard=FluentUI::card(tr("探测器读数单位"),settingsPage);
    auto *hintUnit=FluentUI::title(
        tr("仅改显示标签，不换算数值。原生单位为 ℃、mg/m³、ppm；烟雾或 CO 选 % 不会计算百分比，仅在数值本身已表示百分比时使用。"),
        "bodyQuiet",settingsPage);
    hintUnit->setWordWrap(true);
    unitCard->addWidget(hintUnit);
    auto *unitForm=new QFormLayout;
    unitForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const auto preferences=Readout::saved();
    const std::array<QString,Readout::Count> names{tr("温度"),tr("烟雾"),tr("CO")};
    const std::array<QString,Readout::Count> ids{QStringLiteral("Temperature"),QStringLiteral("Smoke"),QStringLiteral("Co")};
    std::array<QComboBox *,Readout::Count> choices{};
    std::array<QLineEdit *,Readout::Count> custom{};
    for (int i=0;i<Readout::Count;++i) {
        auto *controls=new QWidget;
        auto *stack=new QVBoxLayout(controls);
        stack->setContentsMargins(0,0,0,0);
        stack->setSpacing(4);
        auto *combo=new QComboBox(controls);
        choices[i]=combo;
        const auto presets=Readout::presets(static_cast<Readout::Metric>(i));
        combo->addItems(presets);
        combo->addItem(tr("自定义标签"));
        combo->setCurrentIndex(preferences[i].selection);
        combo->setObjectName(QStringLiteral("detectorUnitChoice")+ids[i]);
        combo->setAccessibleName(tr("%1单位标签").arg(names[i]));
        auto *input=new QLineEdit(preferences[i].custom,controls);
        custom[i]=input;
        input->setObjectName(QStringLiteral("detectorUnitCustom")+ids[i]);
        input->setAccessibleName(tr("%1自定义标签").arg(names[i]));
        input->setPlaceholderText(tr("不超过 16 个字符"));
        input->setVisible(combo->currentIndex()==presets.size());
        connect(combo,QOverload<int>::of(&QComboBox::currentIndexChanged),input,
                [input,count=int(presets.size())](int index){input->setVisible(index==count);});
        stack->addWidget(combo);
        stack->addWidget(input);
        auto *caption=new QLabel(names[i]);
        caption->setBuddy(combo);
        unitForm->addRow(caption,controls);
    }
    unitCard->addLayout(unitForm);
    auto *unitResult=FluentUI::title(QString(),"bodyQuiet",settingsPage);
    unitResult->setObjectName(QStringLiteral("detectorUnitResult"));
    unitResult->setWordWrap(true);
    unitCard->addWidget(unitResult);
    auto *saveUnits=new QPushButton(tr("保存读数单位标签"));
    saveUnits->setObjectName(QStringLiteral("saveDetectorUnits"));
    unitCard->addWidget(saveUnits,0,Qt::AlignLeft);
    connect(saveUnits,&QPushButton::clicked,this,[=]{
        Readout::Units units{};
        for (int i=0;i<Readout::Count;++i) {
            units[i]={choices[i]->currentIndex(),custom[i]->text()};
            const auto metric=static_cast<Readout::Metric>(i);
            if (units[i].selection==int(Readout::presets(metric).size())) {
                const auto error=Readout::validateCustom(metric,units[i].custom);
                if (!error.isEmpty()) {
                    unitResult->setText(tr("%1：%2").arg(names[i],error));
                    custom[i]->setFocus();
                    return;
                }
            }
        }
        const auto error=Readout::save(units);
        if (error.isEmpty())
            applyUnits(units);
        unitResult->setText(error.isEmpty() ? tr("已保存。读数标签已更新，数值不变。") : error);
    });
    settings->addWidget(unitCard->parentWidget());
    auto *network = FluentUI::card(tr("本机通信"), settingsPage);
    auto *networkForm = new QFormLayout;
    networkForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const auto saved = ConfigManager::savedNetworkSettings();
    const auto addNumber = [this, networkForm](const QString &label, int value, int maximum,
                                                const QString &name) {
        auto *input = new QSpinBox;
        input->setRange(1, maximum);
        input->setValue(value);
        auto *box = FluentUI::numberBox(input, tr("减小%1").arg(label), tr("增大%1").arg(label), name);
        auto *caption = new QLabel(label);
        caption->setBuddy(box->focusProxy());
        box->focusProxy()->setAccessibleName(label);
        networkForm->addRow(caption, box);
        return input;
    };
    const auto addText = [networkForm](const QString &label, const QString &value, const QString &name) {
        auto *input = new QLineEdit(value);
        input->setObjectName(name);
        input->setAccessibleName(label);
        networkForm->addRow(label, input);
        return input;
    };
    auto *udpPort = addNumber(tr("UDP 监听端口"), saved.udpPort, 65535, QStringLiteral("localUdpPort"));
    auto *allowed = addText(tr("允许的 UDP 来源 IP"), saved.allowedIPs.join(QStringLiteral(", ")),
                            QStringLiteral("localUdpAllowedIps"));
    allowed->setPlaceholderText(tr("多个 IPv4 地址用逗号分隔"));
    auto *canRxIp = addText(tr("CAN 接收来源 IP"), saved.canRxAddress, QStringLiteral("localCanRxIp"));
    auto *canRxPort = addNumber(tr("CAN 监听端口"), saved.canRxPort, 65535, QStringLiteral("localCanRxPort"));
    auto *canTxIp = addText(tr("CAN 发送目标 IP"), saved.canTxAddress, QStringLiteral("localCanTxIp"));
    auto *canTxPort = addNumber(tr("CAN 发送目标端口"), saved.canTxPort, 65535, QStringLiteral("localCanTxPort"));
    auto *udpTimeout = addNumber(tr("UDP 离线超时（秒）"), saved.timeoutSec,
                                  ConfigManager::maxTimeoutSec, QStringLiteral("localUdpTimeout"));
    auto *canTimeout = addNumber(tr("CAN 离线超时（秒）"), saved.canTimeoutSec,
                                  ConfigManager::maxTimeoutSec, QStringLiteral("localCanTimeout"));
    network->addLayout(networkForm);
    auto *networkMessage = FluentUI::title(tr("保存后重新打开上位机生效。"), "bodyQuiet", settingsPage);
    networkMessage->setWordWrap(true);
    network->addWidget(networkMessage);
    auto *saveNetwork = new QPushButton(tr("保存本机通信设置"));
    saveNetwork->setObjectName(QStringLiteral("saveLocalNetworkSettings"));
    network->addWidget(saveNetwork, 0, Qt::AlignLeft);
    connect(saveNetwork, &QPushButton::clicked, this, [=] {
        LocalNetworkSettings input;
        input.udpPort = udpPort->value();
        input.allowedIPs = allowed->text().split(QRegularExpression(QStringLiteral("[,，\\s]+")), Qt::SkipEmptyParts);
        input.canRxAddress = canRxIp->text();
        input.canRxPort = canRxPort->value();
        input.canTxAddress = canTxIp->text();
        input.canTxPort = canTxPort->value();
        input.timeoutSec = udpTimeout->value();
        input.canTimeoutSec = canTimeout->value();
        const auto error = ConfigManager::saveNetworkSettings(input);
        networkMessage->setText(error.isEmpty() ? tr("已保存。重新打开上位机后生效，控制器不受影响。") : error);
    });
    settings->addWidget(network->parentWidget());
    auto *endpoint=FluentUI::card(tr("维护连接"),settingsPage);
    auto *endpointForm=new QFormLayout;
    endpointForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    auto *targetIp=new QLineEdit(WidetempMaintenance::savedAddress().toString());
    targetIp->setObjectName(QStringLiteral("maintenanceTargetIp"));
    auto *targetLabel=new QLabel(tr("控制器维护口 IP"));
    targetLabel->setBuddy(targetIp);
    targetIp->setAccessibleName(targetLabel->text());
    endpointForm->addRow(targetLabel,targetIp);
    endpoint->addLayout(endpointForm);
    auto *targetResult=FluentUI::title(
        tr("Modbus、设备配置和文件传输共用。仅设置上位机连接目标，不改控制器或本机网卡。"),
        "bodyQuiet",settingsPage);
    targetResult->setObjectName(QStringLiteral("maintenanceTargetMessage"));
    targetResult->setWordWrap(true);
    endpoint->addWidget(targetResult);
    auto *saveTarget=new QPushButton(tr("保存维护目标 IP"));
    saveTarget->setObjectName(QStringLiteral("saveMaintenanceTargetIp"));
    endpoint->addWidget(saveTarget,0,Qt::AlignLeft);
    connect(saveTarget,&QPushButton::clicked,this,[=]{
        const auto error=WidetempMaintenance::saveAddress(targetIp->text());
        if (error.isEmpty()) {
            targetIp->setText(WidetempMaintenance::savedAddress().toString());
            modbus->refreshMaintenanceTarget();
        }
        targetResult->setText(error.isEmpty()
            ? tr("已保存。Modbus 请断开并重新连接；设备配置需先读取新设备。进行中的操作不切换。")
            : error);
    });
    settings->insertWidget(1,endpoint->parentWidget());
    auto *about=FluentUI::card(tr("关于"),settingsPage);
    about->addWidget(new QLabel(tr("宽温灭火上位机 · 版本 %1").arg(QCoreApplication::applicationVersion()),settingsPage));
    settings->addWidget(about->parentWidget());
    settings->addStretch();

    // Give legacy pages their own scroll viewport; the app window itself never
    // inherits the minimum width of a large Designer form.
    for(int i=0;i<ui->tabWidget->count();++i) {
        auto *page=ui->tabWidget->widget(i);
        if (page==ui->tab || page==maintenance) continue;
        auto *view=new QScrollArea;
        view->setFrameShape(QFrame::NoFrame);
        view->setWidgetResizable(true);
        const auto name=ui->tabWidget->tabText(i);
        ui->tabWidget->removeTab(i);
        view->setWidget(page);
        ui->tabWidget->insertTab(i,view,name);
    }
    auto *settingsScroll=new QScrollArea;
    settingsScroll->setFrameShape(QFrame::NoFrame);
    settingsScroll->setWidgetResizable(true);
    settingsScroll->setWidget(settingsPage);
    const int settingsIndex=ui->tabWidget->addTab(settingsScroll,tr("设置"));

    auto *rail=new QFrame(ui->centralwidget);
    rail->setObjectName(QStringLiteral("rail"));
    rail->setFixedWidth(176);
    auto *railLayout=new QVBoxLayout(rail);
    railLayout->setContentsMargins(12,16,12,12);
    railLayout->setSpacing(12);
    auto *railTitle=FluentUI::title(tr("宽温灭火上位机"),"brand",rail);
    auto *railHead=new QHBoxLayout;
    auto *toggle=new QToolButton(rail);
    toggle->setObjectName(QStringLiteral("navigationToggle"));
    toggle->setText(QStringLiteral("☰"));
    toggle->setToolTip(tr("折叠或展开导航"));
    toggle->setAccessibleName(toggle->toolTip());
    toggle->setAutoRaise(true);
    toggle->setFixedSize(34,32);
    railHead->addWidget(toggle);
    railHead->addWidget(railTitle,1);
    railLayout->addLayout(railHead);
    auto *nav=new QListWidget(rail);
    nav->setObjectName(QStringLiteral("primaryNav"));
    nav->setAccessibleName(tr("主导航"));
    nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    for(int i=0;i<settingsIndex;++i) {
        const int icon=i==4 ? 7 : i>=7 ? i+1 : i;
        auto *item=new QListWidgetItem(FluentUI::pageIcon(icon,qApp->palette().windowText().color()),
                                      ui->tabWidget->tabText(i),nav);
        item->setSizeHint(QSize(0,36));
        item->setToolTip(item->text());
        item->setData(Qt::AccessibleTextRole,item->text());
        item->setData(Qt::UserRole,icon);
    }
    nav->setItemDelegate(new FluentUI::NavigationLabels(nav));
    railLayout->addWidget(nav,1);
    auto *gear=new QPushButton(FluentUI::gear(qApp->palette().windowText().color()),tr("设置"),rail);
    gear->setObjectName(QStringLiteral("settingsNav"));
    gear->setAccessibleName(tr("上位机设置"));
    gear->setCheckable(true);
    gear->setMinimumHeight(36);
    railLayout->addWidget(gear);
    ui->gridLayout_5->setContentsMargins(0,0,0,0);
    ui->gridLayout_5->setSpacing(0);
    ui->gridLayout_5->removeWidget(ui->tabWidget);
    ui->gridLayout_5->addWidget(rail,0,0);
    ui->gridLayout_5->addWidget(ui->tabWidget,0,1);
    ui->gridLayout_5->setColumnStretch(1,1);
    connect(nav,&QListWidget::currentRowChanged,this,[this](int row){ if(row>=0)ui->tabWidget->setCurrentIndex(row); });
    connect(ui->tabWidget,&QTabWidget::currentChanged,this,[nav,gear,settingsIndex](int row){
        nav->setCurrentRow(row==settingsIndex ? -1 : row);
        gear->setChecked(row==settingsIndex);
    });
    connect(gear,&QPushButton::clicked,this,[this,settingsIndex,gear]{
        ui->tabWidget->setCurrentIndex(settingsIndex);
        gear->setChecked(true);
    });
    connect(count,QOverload<int>::of(&QSpinBox::valueChanged),this,[this,count,modbus,applyCount,describeCount](int value){
        modbus->setDisplayCount(value);
        const int persisted=modbus->displayCount();
        if (persisted!=value) {
            const QSignalBlocker restore(count);
            count->setValue(persisted);
            statusBar()->showMessage(tr("无法保存探测器数量，仍使用原设置。"),5000);
        }
        applyCount(persisted);
        describeCount(persisted);
    });
    const auto applyRail=[rail,nav,gear,railTitle,toggle](bool compact){
        toggle->setChecked(compact);
        if(nav->property("compact").isValid() && nav->property("compact").toBool()==compact) return;
        rail->setFixedWidth(compact ? 58 : 204);
        railTitle->setVisible(!compact);
        nav->setProperty("compact",compact);
        nav->viewport()->update();
        gear->setProperty("compact",compact);
        gear->setText(compact ? QString() : tr("设置"));
        gear->style()->unpolish(gear);
        gear->style()->polish(gear);
    };
    toggle->setCheckable(true);
    connect(toggle,&QToolButton::clicked,this,applyRail);
    const bool initiallyCompact=width()<1008;
    new FluentUI::ResizeObserver(this,[this,applyRail,lastCompact=initiallyCompact]() mutable {
        const bool compact=width()<1008;
        if (compact==lastCompact) return;
        lastCompact=compact;
        applyRail(compact);
    });
    applyRail(initiallyCompact);
    const auto updateTheme=[this,gear,nav,list](int index){
        FluentUI::requestNativeScheme(index);
        const bool dark=FluentUI::useDark(index);
        FluentUI::applyTheme(dark);
        FluentUI::applyNativeTitleBar(*this,dark);
        const auto color=qApp->palette().windowText().color();
        gear->setIcon(FluentUI::gear(color));
        for (int i=0;i<nav->count();++i) {
            auto *item=nav->item(i);
            item->setIcon(FluentUI::pageIcon(item->data(Qt::UserRole).toInt(),color));
        }
        const auto accent=qApp->palette().color(QPalette::Highlight);
        for (auto *label : list->findChildren<QLabel *>()) {
            const auto icon=label->property("maintenanceIcon");
            if (icon.isValid())
                label->setPixmap(FluentUI::pageIcon(icon.toInt(),accent).pixmap(18,18));
        }
    };
    connect(theme,QOverload<int>::of(&QComboBox::currentIndexChanged),this,[this,theme,updateTheme](int index){
        if (!LocalPreferences::saveThemeChoice(index)) {
            const QSignalBlocker restore(theme);
            theme->setCurrentIndex(LocalPreferences::themeChoice());
            statusBar()->showMessage(tr("无法保存主题，仍使用原设置。"),5000);
            return;
        }
        updateTheme(index);
    });
#if QT_VERSION >= QT_VERSION_CHECK(6,5,0)
    connect(QGuiApplication::styleHints(),&QStyleHints::colorSchemeChanged,this,[theme,updateTheme]{
        if(theme->currentIndex()==2 || FluentUI::highContrast()) updateTheme(theme->currentIndex());
    },Qt::QueuedConnection);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6,10,0)
    connect(QGuiApplication::styleHints()->accessibility(), &QAccessibilityHints::contrastPreferenceChanged,
            this,[theme,updateTheme]{ updateTheme(theme->currentIndex()); },Qt::QueuedConnection);
#endif
#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6,0,0)
    m_lastSystemContrast=FluentUI::highContrast();
    connect(this,&MainWindow::systemContrastChanged,this,[theme,updateTheme]{
        updateTheme(theme->currentIndex());
    });
#endif
    nav->setCurrentRow(0);
}

#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6,0,0)
bool MainWindow::nativeEvent(const QByteArray &type, void *message, qintptr *result)
{
    auto *msg=static_cast<MSG *>(message);
    if (msg->message==WM_SETTINGCHANGE || msg->message==WM_THEMECHANGED ||
        msg->message==WM_SYSCOLORCHANGE || msg->message==WM_ACTIVATE) {
        // Both notifications may arrive for the same change, before the new palette is final.
        if (!m_contrastCheckQueued) {
            m_contrastCheckQueued=true;
            QTimer::singleShot(0,this,[this]{
                m_contrastCheckQueued=false;
                const bool active=FluentUI::highContrast();
                if (m_lastSystemContrast!=active) {
                    m_lastSystemContrast=active;
                    emit systemContrastChanged();
                }
            });
        }
    }
    return QMainWindow::nativeEvent(type,message,result);
}
#endif

MainWindow::~MainWindow()
{
    delete ui;
}

void MainWindow::resetDeviceStatusUi()
{
    initStatusLabels(); // 复用你已经写好的初始化方法
}


void MainWindow::on_btnStart_clicked()
{
    m_controller->startFireMonitoring();
}

void MainWindow::on_btnStop_clicked()
{
    m_controller->stopFireMonitoring();
}

void MainWindow::updateStatus(const QString &msg)
{
    if (msg.contains("启动")) {
        // 显示 start 图标 + 文本，并且进行等比例压缩
        StyleHelper::setLabelTextColor(ui->lblStatus, msg, QStringLiteral("green"));
    } else if (msg.contains("停止")) {
        // 显示 stop 图标 + 文本，并且进行等比例压缩
        StyleHelper::setLabelTextColor(ui->lblStatus, msg, QStringLiteral("red"));
    } else {
        ui->lblStatus->setText(msg);
    }
}

void MainWindow::initStatusLabels()
{
    // ---------- 基础字段 ----------
    StyleHelper::setLabelTextColor(ui->lblHeartbeat, "——", QString("gray"));
    // StyleHelper::setLabelTextColor(ui->lblHeaderCheck, "——", QString("gray"));
    // StyleHelper::setLabelTextColor(ui->lblChecksumCheck, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblBatteryNo, "——", QString("gray"));
    // StyleHelper::setLabelTextColor(ui->lblManufacturer, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblVersion, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblDeviceIP, "——", QString("gray"));

    // ---------- 报警、故障 ----------
    StyleHelper::setLabelTextColor(ui->lblAlarmLevel2, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblAlarmLevel1, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblBmsTimeout, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblStorageFault, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblBusShort, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblBusOpen, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblSprayStateFault, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblTankPressureAbnormal, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblAgentSprayed, "——", QString("gray"));
    StyleHelper::setLabelTextColor(ui->lblValveStarted, "——", QString("gray"));

    // ---------- 32 个探头 ----------
    for (int i = 0; i < 32; ++i) {
        // 温度、BMS温度、烟雾、CO
        QLabel* lblBms   = findChild<QLabel*>(QString("label_BMStemp_%1").arg(i + 1));
        QLabel* lblTemp  = findChild<QLabel*>(QString("label_temp_%1").arg(i + 1));
        QLabel* lblSmoke = findChild<QLabel*>(QString("label_smoke_%1").arg(i + 1));
        QLabel* lblCO    = findChild<QLabel*>(QString("label_COlevel_%1").arg(i + 1));

        if (lblBms)   StyleHelper::setLabelTextColor(lblBms, "——", QString("gray"));
        if (lblTemp)  StyleHelper::setLabelTextColor(lblTemp, "——", QString("gray"));
        if (lblSmoke) StyleHelper::setLabelTextColor(lblSmoke, "——", QString("gray"));
        if (lblCO)    StyleHelper::setLabelTextColor(lblCO, "——", QString("gray"));

        // 探头状态 + 类型
        QLabel* lblStatus = findChild<QLabel*>(QString("lblProbeStatus_%1").arg(i + 1));
        QLabel* lblType   = findChild<QLabel*>(QString("lblProbeType_%1").arg(i + 1));
        if (lblStatus) StyleHelper::setLabelTextColor_Arial1(lblStatus, "——", QString("gray"));
        if (lblType)   StyleHelper::setLabelTextColor_Arial1(lblType, "——", QString("gray"));
    }


}


void MainWindow::updateDeviceStatus(const DeviceStatus &st)
{
    // ------------ 心跳及基础校验 ------------
    m_totalHeartbeat++;
    m_heartbeatCounter++;

    // Heartbeat 在线时白色，离线检测逻辑在定时器中会把它变红
    //StyleHelper::setLabelTextColor(ui->lblHeartbeat, QString::number(m_totalHeartbeat), false);
    //
    StyleHelper::setLabelTextColor(ui->lblHeartbeat, QString::number(st.heartbeat), QString("white"));

    // 帧头、校验结果显示：OK 白色 / FAIL 红色
    // StyleHelper::setLabelTextColor(ui->lblHeaderCheck, st.headerValid ? "OK" : "FAIL", !st.headerValid);
    // StyleHelper::setLabelTextColor(ui->lblChecksumCheck, st.checksumValid ? "OK" : "FAIL", !st.checksumValid);

    // 速度如果启用，保证字体白色
    // StyleHelper::setLabelTextColor(ui->lblSpeed, QString::number(st.speed10x / 10.0, 'f', 1), false);

    // 基本信息白色显示
    StyleHelper::setLabelTextColor(ui->lblBatteryNo, QString::number(st.batteryCabinetNo), false);
    // StyleHelper::setLabelTextColor(ui->lblManufacturer, QString::number(st.manufacturerCode), false);

    // ------------ 32 探头状态/类型 ------------
    for (int i = 0; i < st.probes.size(); ++i) {
        QLabel* lblStatus = findChild<QLabel*>(QString("lblProbeStatus_%1").arg(i + 1));
        QLabel* lblType   = findChild<QLabel*>(QString("lblProbeType_%1").arg(i + 1));

        // --- 探头状态 ---
        QString statusText, statusColor;
        switch (st.probes[i].status) {
        case 1: statusText = "正常"; statusColor = "white"; break;
        case 2: statusText = "故障"; statusColor = "red"; break;
        case 3: statusText = "污染"; statusColor = "red"; break;
        case 4: statusText = "报警"; statusColor = "red"; break;
        case 5: statusText = "隔离"; statusColor = "red"; break;
        case 6: statusText = "离线"; statusColor = "red"; break;
        default: statusText = "——"; statusColor = "white"; break;
        }
        StyleHelper::setLabelTextColor_Arial1(lblStatus, statusText, statusColor);

        // --- 探头类型 ---
        QString typeText, typeColor;
        switch (st.probes[i].type) {
        case 0: typeText = "未安装"; typeColor = "white"; break;
        case 1: typeText = "粒子感烟感温"; typeColor = "white"; break;
        case 2: typeText = "感温"; typeColor = "white"; break;
        case 3: typeText = "火焰"; typeColor = "white"; break;
        case 4: typeText = "感温线缆、火探管"; typeColor = "white"; break;
        case 5: typeText = "感烟"; typeColor = "white"; break;
        default: typeText = "——"; typeColor = "white"; break;
        }
        StyleHelper::setLabelTextColor_Arial1(lblType, typeText, typeColor);
    }

    // ------------ 报警与通信/故障状态 ------------
    StyleHelper::setLabelTextColor(ui->lblAlarmLevel2, st.alarmLevel2 ? "报警" : "正常", st.alarmLevel2);
    StyleHelper::setLabelTextColor(ui->lblAlarmLevel1, st.alarmLevel1 ? "报警" : "正常", st.alarmLevel1);
    StyleHelper::setLabelTextColor(ui->lblBmsTimeout,   st.bmsTimeout ? "超时" : "正常", st.bmsTimeout);
    StyleHelper::setLabelTextColor(ui->lblStorageFault, st.storageFault ? "故障" : "正常", st.storageFault);
    StyleHelper::setLabelTextColor(ui->lblBusShort,     st.busShort ? "短路" : "正常", st.busShort);
    StyleHelper::setLabelTextColor(ui->lblBusOpen,      st.busOpen  ? "开路" : "正常", st.busOpen);

    //StyleHelper::setLabelTextColor(ui->lblPressureSensorFault,  st.pressureSensorFault ? "异常" : "正常", st.pressureSensorFault);//压力变送器故障弃用
    StyleHelper::setLabelTextColor(ui->lblSprayStateFault,      st.sprayStateFault ? "异常" : "正常", st.sprayStateFault);
    StyleHelper::setLabelTextColor(ui->lblTankPressureAbnormal, st.tankPressureAbnormal ? "异常" : "正常", st.tankPressureAbnormal);
    StyleHelper::setLabelTextColor(ui->lblAgentSprayed,         st.agentSprayed ? "已喷放" : "未喷放", st.agentSprayed);
    StyleHelper::setLabelTextColor(ui->lblValveStarted,         st.valveStarted ? "启动" : "未启动", st.valveStarted);

    // ------------ 压力值与软件版本 ------------(弃用)
    //StyleHelper::setLabelTextColor(ui->lblPressureVal,
    //                               QString::number(st.pressureValue, 'f', 1) + " MPa", false);
    QString ver = "——";
    if (!st.versionText.isEmpty()) {
        ver = st.versionChar;
        if (!st.versionChar.isEmpty())
            ver += st.versionText;
    }
    StyleHelper::setLabelTextColor(ui->lblVersion, ver, QString("white"));

    // ------------ 探头温度/烟雾/CO 数据 ------------
    for (int i = 0; i < st.probeData.size(); ++i) {

        // ====== BMS温度 ======
        QLabel* lblBms = findChild<QLabel*>(QString("label_BMStemp_%1").arg(i + 1));
        int rawBms = st.probeData[i].bmsTemp;
        if (lblBms) {
            if (rawBms == 255) {
                StyleHelper::setLabelTextColor(lblBms, "--", QString("gray"));
            } else {
                double tempC = (rawBms / 165.0) * 165 - 40;
                if (tempC >= -40.0 && tempC <= 125.0) {
                    StyleHelper::setLabelTextColor(lblBms, QString::number(tempC, 'f', 1), QString("white"));
                } else {
                    StyleHelper::setLabelTextColor(lblBms, QString::number(tempC, 'f', 1), QString("red"));
                }
            }
        }

        // ====== 普通温度 ======
        QLabel* lblTemp = findChild<QLabel*>(QString("label_temp_%1").arg(i + 1));
        int rawTemp = st.probeData[i].temp;
        if (lblTemp) {
            if (rawTemp == 255) {
                StyleHelper::setLabelTextColor(lblTemp, "--", QString("gray"));
            } else {
                double tempC = (rawTemp / 165.0) * 165 - 40;
                if (tempC >= -40.0 && tempC <= 125.0) {
                    StyleHelper::setLabelTextColor(lblTemp, QString::number(tempC, 'f', 1), QString("white"));
                } else {
                    StyleHelper::setLabelTextColor(lblTemp, QString::number(tempC, 'f', 1), QString("red"));
                }
            }
        }

        // ====== 烟雾值 ======
        QLabel* lblSmoke = findChild<QLabel*>(QString("label_smoke_%1").arg(i + 1));
        int rawSmoke = st.probeData[i].smoke;
        if (lblSmoke) {
            if (rawSmoke == 255) {
                StyleHelper::setLabelTextColor(lblSmoke, "--", QString("gray"));
            } else {
                double smokeVal = rawSmoke * 3.0;
                StyleHelper::setLabelTextColor(lblSmoke, QString::number(smokeVal, 'f', 1), QString("white"));
            }
        }

        // ====== CO值 ======
        QLabel* lblCO = findChild<QLabel*>(QString("label_COlevel_%1").arg(i + 1));
        int rawCO = st.probeData[i].coLevel;
        if (lblCO) {
            if (rawCO == 255) {
                StyleHelper::setLabelTextColor(lblCO, "--", QString("gray"));
            } else {
                double coVal = rawCO * 10.0;
                StyleHelper::setLabelTextColor(lblCO, QString::number(coVal, 'f', 1), QString("white"));
            }
        }
    }


    // ------------ 设备信息（白色） ------------
    if (ui->lblDeviceIP) {
        QString ip = st.ipAddress;
        if (ip.startsWith("::ffff:"))
            ip = ip.mid(7);
        StyleHelper::setLabelTextColor(ui->lblDeviceIP, ip, false);
    }
}
