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
constexpr int DraftVersion = 4;
QString tr(const char *source) { return QObject::tr(source); }

const auto FullSchema = QStringLiteral("widetemp-device-configuration");
constexpr std::array<size_t, 7> NumericIndices{
    Smoke, TempWarn, TempAlarm, DetectorCount, DetectorMask, BmsMask, Brightness};
const std::array<QString, 7> NumericKeys{
    QStringLiteral("smokeThreshold"), QStringLiteral("temperatureWarning"),
    QStringLiteral("temperatureAlarm"), QStringLiteral("detectorCount"),
    QStringLiteral("detectorMask"), QStringLiteral("bmsMask"),
    QStringLiteral("brightness")};
const auto ProjectNameKey = QStringLiteral("projectName");

bool projectNameBytesValid(const FullConfig &v)
{
    bool ended = false;
    bool any = false;
    for (size_t i = 0; i < ProjectNameWords * 2; ++i) {
        const quint16 w = v[ProjectNameStart + i / 2];
        const quint8 ch = static_cast<quint8>((i & 1) == 0 ? (w >> 8) : (w & 0xFF));
        if (!ended) {
            if (ch == 0) {
                ended = true;
            } else if (ch < 0x21 || ch > 0x7E) {
                return false;
            } else {
                any = true;
            }
        } else if (ch != 0) {
            return false;
        }
    }
    return any && ended;
}
}

bool validProjectName(const QString &name)
{
    if (name.isEmpty() || name.size() > ProjectNameMaxLen)
        return false;
    for (const QChar c : name) {
        const ushort u = c.unicode();
        if (u < 0x21 || u > 0x7E)
            return false;
    }
    return true;
}

QString projectName(const FullConfig &values)
{
    QByteArray raw;
    raw.reserve(ProjectNameWords * 2);
    for (size_t i = 0; i < ProjectNameWords; ++i) {
        const quint16 w = values[ProjectNameStart + i];
        const char hi = static_cast<char>(w >> 8);
        const char lo = static_cast<char>(w & 0xFF);
        if (hi == '\0')
            break;
        raw.append(hi);
        if (lo == '\0')
            break;
        raw.append(lo);
    }
    return QString::fromLatin1(raw);
}

bool setProjectName(FullConfig &values, const QString &name)
{
    if (!validProjectName(name))
        return false;
    const QByteArray ascii = name.toLatin1();
    for (size_t i = 0; i < ProjectNameWords; ++i) {
        const size_t idx0 = i * 2;
        const size_t idx1 = idx0 + 1;
        const quint8 hi = idx0 < static_cast<size_t>(ascii.size())
                              ? static_cast<quint8>(ascii.at(static_cast<int>(idx0))) : 0;
        const quint8 lo = idx1 < static_cast<size_t>(ascii.size())
                              ? static_cast<quint8>(ascii.at(static_cast<int>(idx1))) : 0;
        values[ProjectNameStart + i] = static_cast<quint16>((hi << 8) | lo);
    }
    return true;
}

bool validFull(const FullConfig &v)
{
    return v[Smoke] >= 1 && v[Smoke] <= 520 &&
        v[TempWarn] >= 1 && v[TempWarn] <= 200 &&
        v[TempAlarm] > v[TempWarn] && v[TempAlarm] <= 200 &&
        detector_count_valid(v[DetectorCount]) &&
        v[DetectorMask] <= 255 &&
        v[BmsMask] <= 1 &&
        v[Brightness] <= 100 &&
        projectNameBytesValid(v);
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
    if (obj.value(QStringLiteral("schema")).toString() != FullSchema ||
        obj.value(QStringLiteral("version")).toDouble(-1) != DraftVersion ||
        obj.size() != 10) {
        error = tr("不支持此整组配置文件格式或版本。");
        return false;
    }
    FullConfig parsed = Defaults;
    for (size_t i = 0; i < NumericIndices.size(); ++i) {
        const double value = obj.value(NumericKeys[i]).toDouble(-1);
        if (!(value >= 0 && value <= 65535) || static_cast<quint16>(value) != value) {
            error = tr("整组配置含缺失或无效的整数参数。");
            return false;
        }
        parsed[NumericIndices[i]] = static_cast<quint16>(value);
    }
    const auto projVal = obj.value(ProjectNameKey);
    if (!projVal.isString() || !setProjectName(parsed, projVal.toString())) {
        error = tr("项目名称必须为 1 至 15 个可见 ASCII 字符（不含空格）。");
        return false;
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
    QJsonObject obj{
        {QStringLiteral("schema"), FullSchema},
        {QStringLiteral("version"), DraftVersion}
    };
    for (size_t i = 0; i < NumericIndices.size(); ++i)
        obj.insert(NumericKeys[i], static_cast<int>(values[NumericIndices[i]]));
    obj.insert(ProjectNameKey, projectName(values));
    const auto data = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}
}
