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
const auto Schema = QStringLiteral("widetemp-device-draft");
QString tr(const char *source) { return QObject::tr(source); }
}

bool load(const QString &path, Position &position, QString &error)
{
    QFile file(path);
    error.clear();
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return false;
    }
    const auto data = file.read(MaxFileBytes + 1);
    if (file.error() != QFileDevice::NoError || data.isEmpty() || data.size() > MaxFileBytes) {
        error = tr("配置文件为空、过大或无法读取。");
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        error = tr("配置文件不是有效的 JSON 对象。");
        return false;
    }
    const QJsonObject object = document.object();
    if (object.size() != 3 || object.value(QStringLiteral("schema")).toString() != Schema ||
        object.value(QStringLiteral("version")).toDouble(-1) != 1) {
        error = tr("不支持此配置文件格式或版本。");
        return false;
    }
    const QString value = object.value(QStringLiteral("businessEthernetPosition")).toString();
    if (value == QStringLiteral("A"))
        position = Position::A;
    else if (value == QStringLiteral("B"))
        position = Position::B;
    else {
        error = tr("业务以太网位置必须是 A 或 B。");
        return false;
    }
    return true;
}

bool save(const QString &path, Position position, QString &error)
{
    error.clear();
    if (position != Position::A && position != Position::B) {
        error = tr("请先选择业务以太网 A 或 B 位。");
        return false;
    }
    const QJsonObject object{
        {QStringLiteral("schema"), Schema},
        {QStringLiteral("version"), 1},
        {QStringLiteral("businessEthernetPosition"), position == Position::A ? QStringLiteral("A")
                                                                            : QStringLiteral("B")}
    };
    const auto data = QJsonDocument(object).toJson(QJsonDocument::Indented);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}
}
