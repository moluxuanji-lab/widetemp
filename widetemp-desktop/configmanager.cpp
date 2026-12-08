// configmanager.cpp
#include "configmanager.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDebug>

ConfigManager* ConfigManager::s_instance = nullptr;

ConfigManager::ConfigManager(QObject* parent)
    : QObject(parent)
{
}

ConfigManager* ConfigManager::instance()
{
    if (!s_instance)
        s_instance = new ConfigManager();
    return s_instance;
}

bool ConfigManager::loadConfig(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "无法读取配置文件:" << path;
        return false;
    }

    QByteArray data = file.readAll();
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError) {
        qWarning() << "JSON解析错误:" << err.errorString();
        return false;
    }

    if (!doc.isObject()) return false;
    QJsonObject root = doc.object();
    QJsonObject net = root.value("network").toObject();
    QJsonArray arr = net.value("devices").toArray();

    m_devices.clear();
    for (const QJsonValue& v : arr) {
        QJsonObject o = v.toObject();
        DeviceConfig dev;
        dev.name = o.value("name").toString();
        dev.address = o.value("address").toString();
        dev.port = static_cast<quint16>(o.value("port").toInt());
        m_devices.append(dev);
    }

    m_defaultPort = static_cast<quint16>(net.value("defaultPort").toInt(7000));
    QString bo = net.value("byteOrder").toString("little").toLower();
    m_byteOrderLittle = (bo == "little");

    if (net.contains("timeoutSec") && net.value("timeoutSec").isDouble()) {
        m_timeoutSec = net.value("timeoutSec").toInt();
    } else {
        m_timeoutSec = 12;  // 本地默认值，仅当配置文件没字段时使用
    }
    if (net.contains("canTimeoutSec") && net.value("canTimeoutSec").isDouble()) {
        m_canTimeoutSec = net.value("canTimeoutSec").toInt();
    } else {
        m_canTimeoutSec = 3; // 默认值
    }
    qDebug() << "[ConfigManager] canTimeoutSec:" << m_canTimeoutSec;

    if (net.contains("allowedIPs")) {
        QJsonArray ipArr = net.value("allowedIPs").toArray();
        m_allowedIPs.clear();
        for (const QJsonValue& v : ipArr) {
            m_allowedIPs.append(v.toString());
        }
        //qDebug() << "[ConfigManager] allowedIPs:" << m_allowedIPs;
    }
    // qDebug() << "[ConfigManager] Loaded:"
    //          << "devices:" << m_devices.size()
    //          << "defaultPort:" << m_defaultPort
    //          << "byteOrderLittle:" << m_byteOrderLittle;

    if (net.contains("mcuToBms")) {
        QJsonArray arr2 = net.value("mcuToBms").toArray();
        m_mcuToBms.clear();
        for (const QJsonValue& v : arr2) {
            QJsonObject o = v.toObject();
            DeviceConfig dev;
            dev.name = o.value("name").toString();
            dev.address = o.value("address").toString();
            dev.port = static_cast<quint16>(o.value("port").toInt());
            m_mcuToBms.append(dev);
        }
        //qDebug() << "[ConfigManager] mcuToBms list size:" << m_mcuToBms.size();
    }

    if (net.contains("canSendTargets")) {
        QJsonArray arr3 = net.value("canSendTargets").toArray();
        m_canSendTargets.clear();
        for (const QJsonValue& v : arr3) {
            QJsonObject o = v.toObject();
            DeviceConfig dev;
            dev.address = o.value("address").toString();
            dev.port = static_cast<quint16>(o.value("port").toInt());
            m_canSendTargets.append(dev);
        }
        //qDebug() << "[ConfigManager] canSendTargets size:" << m_canSendTargets.size();
    }

    if (net.contains("fireControl")) {
        QJsonObject fc = net.value("fireControl").toObject();
        m_fireControl.multicastAddr = fc.value("multicastAddr").toString("239.255.60.82");
        m_fireControl.port = static_cast<quint16>(fc.value("port").toInt(7300));
        QString bo2 = fc.value("byteOrder").toString("little").toLower();
        m_fireControl.littleEndian = (bo2 == "little");

        // qDebug() << "[ConfigManager] FireControl:"
        //          << m_fireControl.multicastAddr << m_fireControl.port
        //          << "littleEndian=" << m_fireControl.littleEndian;
    } else {
        m_fireControl.multicastAddr = "239.255.60.82";
        m_fireControl.port = 7300;
        m_fireControl.littleEndian = true;

        // qWarning() << "[ConfigManager] FireControl 未配置，使用默认:"
        //            << m_fireControl.multicastAddr << m_fireControl.port
        //            << "littleEndian=" << m_fireControl.littleEndian;
    }

    return true;
}
