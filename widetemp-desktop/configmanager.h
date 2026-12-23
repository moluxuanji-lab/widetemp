#ifndef CONFIGMANAGER_H
#define CONFIGMANAGER_H

#include <QString>
#include <QVector>

struct DeviceConfig
{
    QString name;
    QString address;
    quint16 port;
};

struct LocalNetworkSettings
{
    int canRxPort = 17224;
    int canTxPort = 4001;
    int canTimeoutSec = 3;
    QString canRxAddress = QStringLiteral("192.168.60.100");
    QString canTxAddress = QStringLiteral("192.168.60.100");
    QString canTxBindAddress; // Empty = system default route
};

class ConfigManager
{
public:
    static ConfigManager* instance();

    static constexpr int maxTimeoutSec = 86400;
    static LocalNetworkSettings savedNetworkSettings();
    // Returns a message on failure. Does not alter active sockets or configuration.
    static QString saveNetworkSettings(const LocalNetworkSettings &value);
    void loadSettings();

    bool isLittleEndian() const { return true; }
    int canTimeoutSec() const { return m_network.canTimeoutSec; }
    QString canTxBindAddress() const { return m_network.canTxBindAddress; }
    const QVector<DeviceConfig>& mcuToBmsList() const { return m_mcuToBms; }
    const QVector<DeviceConfig>& canSendTargets() const { return m_canSendTargets; }

private:
    ConfigManager() = default;
    LocalNetworkSettings m_network;
    QVector<DeviceConfig> m_mcuToBms;
    QVector<DeviceConfig> m_canSendTargets;
};

#endif
