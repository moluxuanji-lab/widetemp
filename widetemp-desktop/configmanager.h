#pragma once
#include <QString>
#include <QVariantMap>

struct LocalNetworkSettings { int canTimeoutSec = 3; };

class ConfigManager {
public:
    static ConfigManager *instance();
    static constexpr int maxTimeoutSec = 86400;
    static LocalNetworkSettings savedNetworkSettings();
    static QVariantMap networkPreferences(const LocalNetworkSettings &value);
    static QString saveNetworkSettings(const LocalNetworkSettings &value);
    void loadSettings() { settings=savedNetworkSettings(); }
    int canTimeoutSec() const { return settings.canTimeoutSec; }
private:
    LocalNetworkSettings settings;
};
