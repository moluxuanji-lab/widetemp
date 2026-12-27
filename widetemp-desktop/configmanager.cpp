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

QVariantMap ConfigManager::networkPreferences(const LocalNetworkSettings &value)
{
    // Older clients validate the complete UDP configuration when reading this map.
    const auto key = QStringLiteral("network/local");
    auto payload = LocalPreferences::readValue(key).toMap();
    payload.insert(QStringLiteral("canTimeoutSec"), value.canTimeoutSec);
    return {{key, payload}};
}

QString ConfigManager::saveNetworkSettings(const LocalNetworkSettings &value)
{
    if (value.canTimeoutSec<1 || value.canTimeoutSec>maxTimeoutSec)
        return QStringLiteral("超时必须在 1 至 86400 秒之间。");
    return LocalPreferences::saveValues(networkPreferences(value))
        ? QString{} : QStringLiteral("无法保存 CAN 离线超时。");
}
