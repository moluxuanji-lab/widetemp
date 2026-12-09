#include "configmanager.h"

#include <QCoreApplication>
#include <QDebug>
#include <QHostAddress>
#include <QSettings>
#include <QVariant>

namespace {
const auto networkKey = QStringLiteral("network/local");

QSettings settings()
{
    return QSettings(QSettings::IniFormat, QSettings::UserScope,
                     QStringLiteral("widetemp"), QStringLiteral("czxmhxt"));
}

QString validate(LocalNetworkSettings &value)
{
    const auto portValid = [](int port) { return port >= 1 && port <= 65535; };
    if (!portValid(value.udpPort) || !portValid(value.canRxPort) || !portValid(value.canTxPort))
        return QCoreApplication::translate("LocalNetworkSettings", "端口必须在 1 至 65535 之间。");
    if (value.udpPort == value.canRxPort)
        return QCoreApplication::translate("LocalNetworkSettings", "UDP 和 CAN 的监听端口不能相同。");
    const auto timeoutValid = [](int seconds) { return seconds >= 1 && seconds <= ConfigManager::maxTimeoutSec; };
    if (!timeoutValid(value.timeoutSec) || !timeoutValid(value.canTimeoutSec))
        return QCoreApplication::translate("LocalNetworkSettings", "超时必须在 1 至 86400 秒之间。");

    const auto normalizeIpv4 = [](QString &ip) {
        const QHostAddress address(ip.trimmed());
        if (address.protocol() != QAbstractSocket::IPv4Protocol)
            return false;
        ip = address.toString();
        return true;
    };
    if (!normalizeIpv4(value.canRxAddress) || !normalizeIpv4(value.canTxAddress))
        return QCoreApplication::translate("LocalNetworkSettings", "CAN 接收来源和发送目标必须填写有效的 IPv4 地址。");
    if (value.allowedIPs.isEmpty())
        return QCoreApplication::translate("LocalNetworkSettings", "请至少填写一个允许的来源 IPv4 地址。");
    for (QString &ip : value.allowedIPs) {
        if (!normalizeIpv4(ip))
            return QCoreApplication::translate("LocalNetworkSettings", "来源 IP 列表包含无效的 IPv4 地址。");
    }
    value.allowedIPs.removeDuplicates();
    return {};
}
}

ConfigManager* ConfigManager::instance()
{
    static ConfigManager manager;
    return &manager;
}

LocalNetworkSettings ConfigManager::savedNetworkSettings()
{
    const QVariant stored = settings().value(networkKey);
    if (!stored.isValid())
        return {};
    const QVariantMap values = stored.toMap();
    LocalNetworkSettings value;
    value.udpPort = values.value(QStringLiteral("udpPort")).toInt();
    value.canRxPort = values.value(QStringLiteral("canRxPort")).toInt();
    value.canTxPort = values.value(QStringLiteral("canTxPort")).toInt();
    value.timeoutSec = values.value(QStringLiteral("timeoutSec")).toInt();
    value.canTimeoutSec = values.value(QStringLiteral("canTimeoutSec")).toInt();
    value.canRxAddress = values.value(QStringLiteral("canRxAddress")).toString();
    value.canTxAddress = values.value(QStringLiteral("canTxAddress")).toString();
    value.allowedIPs = values.value(QStringLiteral("allowedIPs")).toStringList();
    if (const auto error = validate(value); !error.isEmpty()) {
        qWarning() << "Invalid local network settings; using defaults:" << error;
        return {};
    }
    return value;
}

QString ConfigManager::saveNetworkSettings(const LocalNetworkSettings &input)
{
    auto value = input;
    if (const auto error = validate(value); !error.isEmpty())
        return error;

    auto store = settings();
    store.setValue(networkKey, QVariantMap{
        {QStringLiteral("udpPort"), value.udpPort},
        {QStringLiteral("canRxPort"), value.canRxPort},
        {QStringLiteral("canTxPort"), value.canTxPort},
        {QStringLiteral("timeoutSec"), value.timeoutSec},
        {QStringLiteral("canTimeoutSec"), value.canTimeoutSec},
        {QStringLiteral("canRxAddress"), value.canRxAddress},
        {QStringLiteral("canTxAddress"), value.canTxAddress},
        {QStringLiteral("allowedIPs"), value.allowedIPs}
    });
    store.sync();
    if (store.status() != QSettings::NoError)
        return QCoreApplication::translate("LocalNetworkSettings", "无法保存本机通信设置。");
    return {};
}

void ConfigManager::loadSettings()
{
    m_network = savedNetworkSettings();
    m_mcuToBms = {{QStringLiteral("MCU_BMS_CAN"), m_network.canRxAddress, quint16(m_network.canRxPort)}};
    m_canSendTargets = {{QString(), m_network.canTxAddress, quint16(m_network.canTxPort)}};
}
