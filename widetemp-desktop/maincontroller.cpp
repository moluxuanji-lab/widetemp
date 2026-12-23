#include "maincontroller.h"
#include <QDebug>
#include "configmanager.h"

MainController::MainController(QObject *parent)
    : QObject(parent)
{
    m_networkManager = new NetworkManager(this);
    m_canReceiver = new CanReceiver(this);
    m_canSender = new CanSender(m_networkManager, this);

    connect(m_networkManager, &NetworkManager::signalCanUdpReceived,
            this, &MainController::onCanUdpReceived);
    connect(m_networkManager, &NetworkManager::signalCanListenError,
            this, &MainController::onCanListenError);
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
                                 ? QStringLiteral("CAN 监听已启动")
                                 : QStringLiteral("CAN 监听启动失败"));
    emit signalCanMonitoringChanged(okCan);
    return okCan;
}

void MainController::stopCanMonitoring()
{
    m_networkManager->stopListeningCan();
    m_canReceiver->resetSession();
    emit signalStatusChanged(QStringLiteral("CAN 监听已停止"));
    emit signalCanMonitoringChanged(false);
}

void MainController::onCanListenError(const QString &reason)
{
    m_canReceiver->resetSession();
    emit signalStatusChanged(QStringLiteral("CAN 监听异常：%1").arg(reason));
    emit signalCanListenError(reason);
    emit signalCanMonitoringChanged(false);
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
