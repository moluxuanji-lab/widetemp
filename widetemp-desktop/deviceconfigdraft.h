// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../lince_FireExitingGuisherController/applications/installed_detectors.h"
#include <QString>
#include <QtGlobal>
#include <array>

namespace DeviceConfigDraft {
using FullConfig = std::array<quint16, 9>;
inline constexpr FullConfig Defaults{'A', 300, 80, 120, 0, 0, 0, 1, 7};
bool validFull(const FullConfig &values);
bool loadFull(const QString &path, FullConfig &values, QString &error);
bool saveFull(const QString &path, const FullConfig &values, QString &error);
}
