#include "configmanager.h"
#include "localpreferences.h"

ConfigManager *ConfigManager::instance()
{
    static ConfigManager manager;
    return &manager;
}

LocalNetworkSettings ConfigManager::savedNetworkSettings()
{
    const int seconds=LocalPreferences::readValue(QStringLiteral("network/local"))
                      .toMap().value(QStringLiteral("canTimeoutSec")).toInt();
    return seconds>=1 && seconds<=maxTimeoutSec ? LocalNetworkSettings{seconds} : LocalNetworkSettings{};
}

QString ConfigManager::saveNetworkSettings(const LocalNetworkSettings &value)
{
    if (value.canTimeoutSec<1 || value.canTimeoutSec>maxTimeoutSec)
        return QStringLiteral("超时必须在 1 至 86400 秒之间。");
    const QVariantMap payload{{QStringLiteral("canTimeoutSec"),value.canTimeoutSec}};
    return LocalPreferences::saveValues({{QStringLiteral("network/local"),payload}})
        ? QString{} : QStringLiteral("无法保存 CAN 离线超时。");
}
