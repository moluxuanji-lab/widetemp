// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QtGlobal>
#include <array>

namespace DeviceConfigDraft {
enum class Position { A, B };
using FullConfig = std::array<quint16, 9>;
inline constexpr FullConfig Defaults{'A', 300, 80, 120, 0, 0, 0, 1, 7};
bool validFull(const FullConfig &values);
bool loadFull(const QString &path, FullConfig &values, QString &error);
bool saveFull(const QString &path, const FullConfig &values, QString &error);

// Local maintenance draft only. Not the desktop's settings or MCU's legacy JSON.
bool load(const QString &path, Position &position, QString &error);
bool save(const QString &path, Position position, QString &error);
}
