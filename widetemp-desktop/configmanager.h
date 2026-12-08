// configmanager.h
#ifndef CONFIGMANAGER_H
#define CONFIGMANAGER_H

#include <QObject>
#include <QVector>
#include <QString>

struct DeviceConfig
{
    QString name;
    QString address;
    quint16 port;
};

struct FireControlConfig {
    QString multicastAddr;
    quint16 port;
    bool littleEndian;
};

class ConfigManager : public QObject
{
    Q_OBJECT
public:
    static ConfigManager* instance();

    bool loadConfig(const QString& path = ":/init/config.json");

    const QVector<DeviceConfig>& devices() const { return m_devices; }
    quint16 defaultPort() const { return m_defaultPort; }
    bool isLittleEndian() const { return m_byteOrderLittle; }
    int timeoutSec() const { return m_timeoutSec; }
    int canTimeoutSec() const { return m_canTimeoutSec; }
    const QStringList& allowedIPs() const { return m_allowedIPs; }
    const QVector<DeviceConfig>& mcuToBmsList() const { return m_mcuToBms; }
    QVector<DeviceConfig> m_canSendTargets;
    const QVector<DeviceConfig>& canSendTargets() const { return m_canSendTargets; }
    const FireControlConfig& fireControl() const { return m_fireControl; }

private:
    explicit ConfigManager(QObject* parent = nullptr);
    QStringList m_allowedIPs;
    static ConfigManager* s_instance;

    QVector<DeviceConfig> m_devices;
    quint16 m_defaultPort = 0;
    bool m_byteOrderLittle = true;
    int m_timeoutSec = 12;
    int m_canTimeoutSec = 3;
    QVector<DeviceConfig> m_mcuToBms;//MCU→BMS地址列表
    FireControlConfig m_fireControl;
};

#endif // CONFIGMANAGER_H
