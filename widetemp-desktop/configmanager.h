#ifndef CONFIGMANAGER_H
#define CONFIGMANAGER_H

#include <QStringList>
#include <QVector>

struct DeviceConfig
{
    QString name;
    QString address;
    quint16 port;
};

struct FireControlConfig
{
    QString multicastAddr;
    quint16 port;
    bool littleEndian;
};

struct LocalNetworkSettings
{
    int udpPort = 7000;
    int canRxPort = 17224;
    int canTxPort = 4001;
    int timeoutSec = 12;
    int canTimeoutSec = 3;
    QString canRxAddress = QStringLiteral("192.168.60.100");
    QString canTxAddress = QStringLiteral("192.168.60.100");
    QStringList allowedIPs = {
        QStringLiteral("192.168.62.16"), QStringLiteral("192.168.62.17"),
        QStringLiteral("192.168.62.18"), QStringLiteral("192.168.62.66"),
        QStringLiteral("192.168.62.67"), QStringLiteral("192.168.62.68")
    };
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

    quint16 defaultPort() const { return quint16(m_network.udpPort); }
    bool isLittleEndian() const { return true; }
    int timeoutSec() const { return m_network.timeoutSec; }
    int canTimeoutSec() const { return m_network.canTimeoutSec; }
    const QStringList& allowedIPs() const { return m_network.allowedIPs; }
    const QVector<DeviceConfig>& mcuToBmsList() const { return m_mcuToBms; }
    const QVector<DeviceConfig>& canSendTargets() const { return m_canSendTargets; }
    const FireControlConfig& fireControl() const { return m_fireControl; }

private:
    ConfigManager() = default;
    LocalNetworkSettings m_network;
    QVector<DeviceConfig> m_mcuToBms;
    QVector<DeviceConfig> m_canSendTargets;
    const FireControlConfig m_fireControl{QStringLiteral("239.255.60.82"), 7300, true};
};

#endif
