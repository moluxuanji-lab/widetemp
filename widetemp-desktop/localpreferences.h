// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LOCALPREFERENCES_H
#define LOCALPREFERENCES_H

#include <QSettings>
#include <QtGlobal>

namespace LocalPreferences {

// Keep the existing path and keys. This is PC-only; controller configuration
// files and writes to the controller are deliberately separate.
inline QSettings open()
{
    return QSettings(QSettings::IniFormat, QSettings::UserScope,
                     QStringLiteral("widetemp"), QStringLiteral("czxmhxt"));
}

inline int themeChoice()
{
    const auto store = open();
    const auto theme = QStringLiteral("appearance/theme");
    const auto legacy = QStringLiteral("appearance/dark");
    if (store.contains(theme))
        return qBound(0, store.value(theme, 2).toInt(), 2);
    return store.contains(legacy) ? (store.value(legacy).toBool() ? 1 : 0) : 2;
}

inline void saveThemeChoice(int choice)
{
    open().setValue(QStringLiteral("appearance/theme"), choice);
}

inline int detectorDisplayCount()
{
    bool valid = false;
    const int count = open().value(QStringLiteral("modbus/detectorDisplayCount"), 32).toInt(&valid);
    return qBound(1, valid ? count : 32, 32);
}

inline int saveDetectorDisplayCount(int count)
{
    const int clamped = qBound(1, count, 32);
    open().setValue(QStringLiteral("modbus/detectorDisplayCount"), clamped);
    return clamped;
}

} // namespace LocalPreferences

#endif // LOCALPREFERENCES_H
