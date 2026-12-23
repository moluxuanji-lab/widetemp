#include "configmanager.h"
#include "localpreferences.h"

#include <QCoreApplication>
#include <QDebug>
#include <QHostAddress>
#include <QSettings>
#include <QVariant>

namespace {
const auto networkKey = QStringLiteral("network/local");

QString validate(LocalNetworkSettings &value)
{
    const auto portValid = [](int port) { return port >= 1 && port <= 65535; };
    if (!portValid(value.canRxPort) || !portValid(value.canTxPort))
        return QCoreApplication::translate("LocalNetworkSettings", "端口必须在 1 至 65535 之间。");
    const auto timeoutValid = [](int seconds) { return seconds >= 1 && seconds <= ConfigManager::maxTimeoutSec; };
    if (!timeoutValid(value.canTimeoutSec))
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
    value.canTxBindAddress = value.canTxBindAddress.trimmed();
    if (!value.canTxBindAddress.isEmpty() && !normalizeIpv4(value.canTxBindAddress))
        return QCoreApplication::translate("LocalNetworkSettings", "CAN 发送本机网卡必须是有效的 IPv4 地址，或留空以自动选择。");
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
    const QVariant stored = LocalPreferences::readValue(networkKey);
    if (!stored.isValid())
        return {};
    const QVariantMap values = stored.toMap();
    LocalNetworkSettings value;
    value.canRxPort = values.value(QStringLiteral("canRxPort")).toInt();
    value.canTxPort = values.value(QStringLiteral("canTxPort")).toInt();
    value.canTimeoutSec = values.value(QStringLiteral("canTimeoutSec")).toInt();
    value.canRxAddress = values.value(QStringLiteral("canRxAddress")).toString();
    value.canTxAddress = values.value(QStringLiteral("canTxAddress")).toString();
    value.canTxBindAddress = values.value(QStringLiteral("canTxBindAddress")).toString();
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

    const QVariantMap payload{
        {QStringLiteral("canRxPort"), value.canRxPort},
        {QStringLiteral("canTxPort"), value.canTxPort},
        {QStringLiteral("canTimeoutSec"), value.canTimeoutSec},
        {QStringLiteral("canRxAddress"), value.canRxAddress},
        {QStringLiteral("canTxAddress"), value.canTxAddress},
        {QStringLiteral("canTxBindAddress"), value.canTxBindAddress}
    };
    if (!LocalPreferences::saveValues({{networkKey,payload}}))
        return QCoreApplication::translate("LocalNetworkSettings", "无法保存本机通信设置。");
    return {};
}

void ConfigManager::loadSettings()
{
    m_network = savedNetworkSettings();
    m_mcuToBms = {{QStringLiteral("MCU_BMS_CAN"), m_network.canRxAddress, quint16(m_network.canRxPort)}};
    m_canSendTargets = {{QString(), m_network.canTxAddress, quint16(m_network.canTxPort)}};
}
