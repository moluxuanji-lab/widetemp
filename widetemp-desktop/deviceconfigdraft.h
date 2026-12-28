// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../lince_FireExitingGuisherController/applications/installed_detectors.h"
#include <QString>
#include <QtGlobal>
#include <array>

namespace DeviceConfigDraft {
enum Index : size_t {
    Smoke = 0,
    TempWarn = 1,
    TempAlarm = 2,
    DetectorCount = 3,
    DetectorMask = 4,
    BmsMask = 5,
    Brightness = 6,
    ProjectNameStart = 7,
    ProjectNameWords = 8,
    FieldCount = 15,
    ProjectNameMaxLen = 15
};
using FullConfig = std::array<quint16, FieldCount>;
inline constexpr FullConfig Defaults{
    300, 80, 120, DETECTOR_CAPACITY, 0, 0, 7,
    0x5769, 0x6465, 0x5465, 0x6D70, 0, 0, 0, 0 /* "WideTemp" */
};
bool validProjectName(const QString &name);
QString projectName(const FullConfig &values);
bool setProjectName(FullConfig &values, const QString &name);
bool validFull(const FullConfig &values);
bool loadFull(const QString &path, FullConfig &values, QString &error);
bool saveFull(const QString &path, const FullConfig &values, QString &error);
}
