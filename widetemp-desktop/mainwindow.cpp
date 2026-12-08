#include "mainwindow.h"
#include "devicemodel.h"
#include "ui_mainwindow.h"
#include "maincontroller.h"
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

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    // 创建主控制器
    m_controller = new MainController(this);

    ui->lblStatus->setText(
        QString("<img src=':/init/image/icon/nostart.png' style='max-width: 35px; max-height: 35px; width: auto; height: auto;'> "
                "<span style='color:red; font-weight: bold; line-height: 30px; vertical-align: middle;'>系统未启动</span>")
        );

    ui->lblStatus_2->setText(
        QString("<img src=':/init/image/icon/unknown.png' "
                "style='max-width: 35px; max-height: 35px; width: auto; height: auto;'> "
                "<span style='color:gray; font-weight: bold; line-height: 35px; vertical-align: middle;'>等待数据</span>")
        );



    // // 给 tab_5 页面加载设备管理界面
    // auto deviceWidget = new DeviceManagerDialog(this);
    // QVBoxLayout *deviceLayout = new QVBoxLayout(ui->widget_3);
    // deviceLayout->setContentsMargins(0,0,0,0);
    // deviceLayout->addWidget(deviceWidget);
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

    //
    // deviceLayout->setContentsMargins(0,0,0,0);
    // deviceLayout->addWidget(deviceWidget);

    connect(m_controller->healthMonitor(), &DeviceHealthMonitor::signalDeviceOffline,
            this, [this](const QString& name){
                Q_UNUSED(name)
                ui->lblStatus_2->setText(
                    QString("<img src=':/init/image/icon/offline.png' "
                            "style='max-width: 35px; max-height: 35px; width: auto; height: auto;'> "
                            "<span style='color:red; font-weight: bold; line-height: 35px; vertical-align: middle;'>离线</span>")
                    );
                    resetDeviceStatusUi();
            });

    connect(m_controller->healthMonitor(), &DeviceHealthMonitor::signalDeviceOnline,
            this, [this](const QString& name){
                Q_UNUSED(name)
                ui->lblStatus_2->setText(
                    QString("<img src=':/init/image/icon/online.png' "
                            "style='max-width: 35px; max-height: 35px; width: auto; height: auto;'> "
                            "<span style='color:green; font-weight: bold; line-height: 35px; vertical-align: middle;'>在线</span>")
                    );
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

    auto tftpPage = new TftpClientWidget(this);
    ui->tabWidget->insertTab(4,tftpPage, "文件传输");

    auto etherPage = new etherconfigwidget(this);
    ui->tabWidget->insertTab(5, etherPage, "以太网配置");
    //QTimer::singleShot(0, etherPage, &etherconfigwidget::startAutoOnAppStart);

    auto *history = new HistoryWidget(this);
    auto *modbus = new ModbusUptimeWidget(this);
    ui->tabWidget->addTab(history, tr("历史记录"));
    connect(modbus, &ModbusUptimeWidget::detectorSnapshotReceived,
            history, &HistoryWidget::recordDetectorSnapshot);
    connect(modbus, &ModbusUptimeWidget::detectorStreamInterrupted,
            history, &HistoryWidget::recordDetectorGap);
    ui->tabWidget->addTab(modbus, tr("Modbus 监测"));
    ui->tabWidget->addTab(new DeviceConfigDraftWidget(this), tr("设备配置"));
}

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
        ui->lblStatus->setText(
            QString("<img src=':/init/image/icon/start.png' style='max-width: 35px; max-height: 35px; width: auto; height: auto;'> "
                    "<span style='color:green; font-weight: bold; line-height: 30px; vertical-align: middle;'>%1</span>").arg(msg)
            );
    } else if (msg.contains("停止")) {
        // 显示 stop 图标 + 文本，并且进行等比例压缩
        ui->lblStatus->setText(
            QString("<img src=':/init/image/icon/stop.png' style='max-width: 35px; max-height: 35px; width: auto; height: auto;'> "
                    "<span style='color:red; font-weight: bold; line-height: 30px; vertical-align: middle;'>%1</span>").arg(msg)
            );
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
