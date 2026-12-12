#include "maincontroller.h"
#include <QDebug>
#include "configmanager.h"

MainController::MainController(QObject *parent)
    : QObject(parent)
{
    m_networkManager = new NetworkManager(this);
    m_dataParser = new DataParser(this);

    connect(this, &MainController::signalDeviceStatusUpdate,
            [](const DeviceStatus &status){
                // 可以用于调试
                qDebug() << "设备:" << status.deviceName
                         << "心跳:" << status.heartbeat
                         << "校验:" << status.checksumValid;
            });
    m_healthMonitor = new DeviceHealthMonitor(this);

    // connect(m_healthMonitor, &DeviceHealthMonitor::signalDeviceOffline,
    //         this, [this](const QString& name){
    //             emit signalStatusChanged(QString("设备 %1 离线").arg(name));
    //         });

    // connect(m_healthMonitor, &DeviceHealthMonitor::signalDeviceOnline,
    //         this, [this](const QString& name){
    //             emit signalStatusChanged(QString("设备 %1 恢复在线").arg(name));
    //         });


    m_canReceiver = new CanReceiver(this);

    m_canSender = new CanSender(m_networkManager, this);
    connect(m_networkManager, &NetworkManager::signalRawDataReceived,
            this, &MainController::onRawDataReceived);
    connect(m_networkManager, &NetworkManager::signalCanUdpReceived,
            this, &MainController::onCanUdpReceived);
}

void MainController::startFireMonitoring()
{
    auto cfg = ConfigManager::instance();
    quint16 firePort = cfg->defaultPort();
    QHostAddress bindAddr = QHostAddress::Any;
    bool okFire = m_networkManager->startListeningFire(bindAddr, firePort);
    emit signalStatusChanged(okFire
                                 ? QString("🔥灭火监听已启动 port=%1").arg(firePort)
                                 : "🔥灭火监听启动失败", okFire);
}

void MainController::stopFireMonitoring()
{
    m_networkManager->stopListeningFire(); // 只关 Fire socket
    emit signalStatusChanged("🔥灭火监听已停止", false);
}

bool MainController::startCanMonitoring()
{
    auto cfg = ConfigManager::instance();
    quint16 canPort = 0;
    if (!cfg->mcuToBmsList().isEmpty())
        canPort = cfg->mcuToBmsList().first().port;
    QHostAddress bindAddr = QHostAddress::Any;
    const bool wasListening = m_networkManager->isListeningCan();
    const bool okCan = m_networkManager->startListeningCan(bindAddr, canPort);
    if (!wasListening || !okCan)
        m_canReceiver->resetSession();
    emit signalStatusChanged(okCan
                                 ? QString("🚚CAN监听已启动 port=%1").arg(canPort)
                                 : "🚚CAN监听启动失败", okCan);
    return okCan;
}

void MainController::stopCanMonitoring()
{
    m_networkManager->stopListeningCan(); // 只关 CAN socket
    m_canReceiver->resetSession();
    emit signalStatusChanged("🚚CAN监听已停止", false);
}

void MainController::onRawDataReceived(const QByteArray &data, const QHostAddress &sender)
{
    // ========= 灭火控制器（320字节）处理 =========
    if (data.size() != 320) {
        qDebug() << "[MainController] 非灭火控制器数据，长度不符，丢弃:" << data.size();
        return;
    }
    auto allowed = ConfigManager::instance()->allowedIPs();
    QString senderIp = sender.toString();
    // 如果是 "::ffff:192.168.x.x" 形式，则只取 IPv4 部分
    if (senderIp.startsWith("::ffff:"))
        senderIp = senderIp.mid(7);

    if (!allowed.isEmpty() && !allowed.contains(senderIp)) {
        qDebug() << "[MainController] 灭火控制器 非允许 IP:" << senderIp;
        return;
    }

    DeviceStatus status;
    status.ipAddress = senderIp;
    status.deviceName = senderIp;

    if (m_dataParser->parsePacket(data, status)) {
        emit signalDeviceStatusUpdate(status);

        m_healthMonitor->updateHeartbeat(status.deviceName);
    } else {
        //LogManager::instance()->logError("灭火控制器数据解析失败 from " + sender.toString());
    }
}

void MainController::onCanUdpReceived(const QByteArray &data, const QHostAddress &sender)
{
#if CAN_FILTER_BY_IP
    QString senderIp = sender.toString();
    if (senderIp.startsWith("::ffff:"))  // 去掉 IPv6 映射前缀
        senderIp = senderIp.mid(7);

    // 从 ConfigManager 读取 mcuToBms 列表的所有 address
    bool ipAllowed = false;
    const auto &mcuList = ConfigManager::instance()->mcuToBmsList();
    for (const auto &dev : mcuList) {
        if (senderIp == dev.address) {
            ipAllowed = true;
            break;
        }
    }
    if (!ipAllowed) {
        qDebug() << "[CAN] 非 mcuToBms 地址:" << senderIp;
        return; // 直接丢弃
    }
#endif

    if (!m_canReceiver) return;
    if (data.size() != 13) {
        qDebug() << "[CAN] invalid data length:" << data.size();
        return;
    }
    m_canReceiver->handleCanUdp(data, senderIp);
}

