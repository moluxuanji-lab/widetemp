// SPDX-License-Identifier: GPL-3.0-or-later
#include "deviceconfigdraft.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QSaveFile>

namespace DeviceConfigDraft {
namespace {
constexpr qint64 MaxFileBytes = 4096;
QString tr(const char *source) { return QObject::tr(source); }
}

namespace {
const auto FullSchema = QStringLiteral("widetemp-device-configuration");
constexpr std::array<size_t, 6> indices{1, 2, 3, 5, 6, 8};
const std::array<QString, 6> FullKeys{
    QStringLiteral("smokeThreshold"), QStringLiteral("temperatureWarning"),
    QStringLiteral("temperatureAlarm"), QStringLiteral("detectorMask"),
    QStringLiteral("bmsMask"), QStringLiteral("brightness")};
}

bool validFull(const FullConfig &v)
{
    return (v[0] == 'A' || v[0] == 'B') && v[1] >= 1 && v[1] <= 520 &&
        v[2] >= 1 && v[3] > v[2] && v[3] <= 200 && v[4] == 0 && v[5] <= 255 &&
        v[6] <= 1 && ((v[7] >= 1 && v[7] <= 3) || detector_count_tagged(v[7])) && v[8] <= 100;
}

bool loadFull(const QString &path, FullConfig &values, QString &error)
{
    QFile file(path);
    error.clear();
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return false;
    }
    const auto data = file.read(MaxFileBytes + 1);
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(data, &parse);
    if (file.error() != QFileDevice::NoError || data.isEmpty() || data.size() > MaxFileBytes ||
        parse.error != QJsonParseError::NoError || !doc.isObject()) {
        error = tr("配置文件为空、过大或格式无效。");
        return false;
    }
    const auto obj = doc.object();
    const double version = obj.value(QStringLiteral("version")).toDouble(-1);
    const bool legacy = version == 1 && obj.size() == 10 &&
        obj.contains(QStringLiteral("businessEthernetPosition")) && obj.contains(QStringLiteral("cabinet"));
    if (obj.value(QStringLiteral("schema")).toString() != FullSchema ||
        (!legacy && !(version == 2 && obj.size() == 8) && !(version == 3 && obj.size() == 9))) {
        error = tr("不支持此整组配置文件格式或版本。");
        return false;
    }
    // Old draft identifiers are never applied to the connected device.
    FullConfig parsed = Defaults;
    for (size_t i = 0; i < indices.size(); ++i) {
        const double value = obj.value(FullKeys[i]).toDouble(-1);
        if (!(value >= 0 && value <= 65535) || static_cast<quint16>(value) != value) {
            error = tr("整组配置含缺失或无效的整数参数。");
            return false;
        }
        parsed[indices[i]] = static_cast<quint16>(value);
    }
    if (version == 3) {
        const int count = obj.value(QStringLiteral("detectorCount")).toInt(-1);
        if (count < 1 || count > DETECTOR_CAPACITY) {
            error = tr("安装探测器数量必须为 1 至 8 的整数。");
            return false;
        }
        parsed[7] = DETECTOR_COUNT_TAG + count;
    }
    if (!validFull(parsed)) {
        error = tr("整组配置含越界的参数。");
        return false;
    }
    values = parsed;
    return true;
}

bool saveFull(const QString &path, const FullConfig &values, QString &error)
{
    error.clear();
    if (!validFull(values)) {
        error = tr("整组配置含越界的参数。");
        return false;
    }
    QJsonObject obj{{QStringLiteral("schema"), FullSchema}, {QStringLiteral("version"), 2}};
    for (size_t i = 0; i < indices.size(); ++i)
        obj.insert(FullKeys[i], static_cast<int>(values[indices[i]]));
    if (detector_count_tagged(values[7])) {
        obj.insert(QStringLiteral("version"), 3);
        obj.insert(QStringLiteral("detectorCount"), int(installed_detectors(values[7])));
    }
    const auto data = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}
}
