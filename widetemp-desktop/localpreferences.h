// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LOCALPREFERENCES_H
#define LOCALPREFERENCES_H

#include <QMutex>
#include <QSettings>
#include <QtGlobal>

namespace LocalPreferences {
inline QSettings open()
{
    return QSettings(QSettings::IniFormat,QSettings::UserScope,
                     QStringLiteral("widetemp"),QStringLiteral("czxmhxt"));
}

inline QMutex &mutex()
{
    static QMutex guard;
    return guard;
}

inline QVariantMap readValues(const QStringList &keys)
{
    QMutexLocker guard(&mutex());
    const auto store = open();
    QVariantMap values;
    for (const auto &key : keys)
        if (store.contains(key))
            values.insert(key,store.value(key));
    return values;
}

inline QVariant readValue(const QString &key,const QVariant &fallback={})
{
    return readValues({key}).value(key,fallback);
}

// setValue() changes the shared same-process cache before atomic sync. Restore
// exact old entries on error before a setting reader can observe rejected data.
inline bool saveValues(const QVariantMap &values)
{
    QMutexLocker guard(&mutex());
    auto store=open();
    store.setFallbacksEnabled(false);
    store.setAtomicSyncRequired(true);
    store.sync();
    if (store.status()!=QSettings::NoError)
        return false;
    QVariantMap originals;
    QStringList missing;
    for (auto it=values.cbegin();it!=values.cend();++it) {
        const auto &key=it.key();
        if (store.contains(key)) {
            originals.insert(key,store.value(key));
        } else {
            missing.append(key);
            // Removing the rejected leaf can remove children of the same path.
            store.beginGroup(key);
            for (const auto &child : store.allKeys())
                originals.insert(key+QLatin1Char('/')+child,store.value(child));
            store.endGroup();
        }
    }
    for (auto it=values.cbegin();it!=values.cend();++it)
        store.setValue(it.key(),it.value());
    store.sync();
    if (store.status()==QSettings::NoError)
        return true;
    for (const auto &key:missing)
        store.remove(key);
    for (auto it=originals.cbegin();it!=originals.cend();++it)
        store.setValue(it.key(),it.value());
    return false;
}

inline int themeChoice()
{
    const auto theme=QStringLiteral("appearance/theme");
    const auto legacy=QStringLiteral("appearance/dark");
    const auto values=readValues({theme,legacy});
    if (values.contains(theme))
        return qBound(0,values.value(theme,2).toInt(),2);
    return values.contains(legacy) ? (values.value(legacy).toBool() ? 1 : 0) : 2;
}

inline bool saveThemeChoice(int choice)
{
    return saveValues({{QStringLiteral("appearance/theme"),choice}});
}

inline int detectorDisplayCount()
{
    bool valid=false;
    const int count=readValue(QStringLiteral("modbus/detectorDisplayCount"),32).toInt(&valid);
    return qBound(1,valid ? count : 32,32);
}

inline int saveDetectorDisplayCount(int count)
{
    const int clamped=qBound(1,count,32);
    return saveValues({{QStringLiteral("modbus/detectorDisplayCount"),clamped}}) ? clamped : detectorDisplayCount();
}
}
#endif
