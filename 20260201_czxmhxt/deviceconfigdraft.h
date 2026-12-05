// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace DeviceConfigDraft {
enum class Position { A, B };

// Local maintenance draft only. Not the desktop's settings or MCU's legacy JSON.
bool load(const QString &path, Position &position, QString &error);
bool save(const QString &path, Position position, QString &error);
}
