// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "localpreferences.h"
#include <QCoreApplication>
#include <QRegularExpression>
#include <array>

namespace DetectorReadoutStyle {
enum Metric { Temperature, Smoke, Co, Count };
struct Choice { int selection=0; QString custom; };
using Units=std::array<Choice,Count>;

inline QStringList presets(Metric metric)
{
    if (metric==Temperature) return {QStringLiteral("℃"),QStringLiteral("摄氏度")};
    if (metric==Smoke) return {QStringLiteral("mg/m³"),QStringLiteral("mg/m^3"),QStringLiteral("毫克/立方米"),QStringLiteral("%")};
    return {QStringLiteral("ppm"),QStringLiteral("百万分之一"),QStringLiteral("%")};
}
inline QString native(Metric metric) { return presets(metric).first(); }
inline QString error(const char *s) { return QCoreApplication::translate("DetectorReadoutStyle",s); }
inline QString validateCustom(Metric metric,const QString &s)
{
    if (s.trimmed().isEmpty() || s.size()>16)
        return error("自定义标签须为 1 至 16 个字符。");
    for (const auto c:s) {
        const auto cat=c.category();
        if (cat==QChar::Other_Control || cat==QChar::Other_Format || cat==QChar::Other_Surrogate ||
            cat==QChar::Separator_Line || cat==QChar::Separator_Paragraph || QStringLiteral("<>&").contains(c))
            return error("自定义标签不能包含换行、控制字符或 <、>、&。");
    }
    auto unit=s.normalized(QString::NormalizationForm_KC).toCaseFolded();
    unit.remove(QRegularExpression(QStringLiteral("\\s+")));
    const std::array<QStringList,Count> forbidden{
        QStringList{QStringLiteral("°f"),QStringLiteral("f"),QStringLiteral("degf"),QStringLiteral("fahrenheit"),
                    QStringLiteral("华氏"),QStringLiteral("华氏度"),QStringLiteral("k"),QStringLiteral("kelvin"),
                    QStringLiteral("开尔文"),QStringLiteral("%")},
        QStringList{QStringLiteral("μg/m3"),QStringLiteral("μg/m^3"),QStringLiteral("ug/m3"),QStringLiteral("ug/m^3"),
                    QStringLiteral("g/m3"),QStringLiteral("g/m^3"),QStringLiteral("kg/m3"),QStringLiteral("kg/m^3"),
                    QStringLiteral("微克/立方米"),QStringLiteral("克/立方米"),QStringLiteral("ppb"),QStringLiteral("ppm")},
        QStringList{QStringLiteral("ppb"),QStringLiteral("ppt"),QStringLiteral("mg/m3"),QStringLiteral("mg/m^3"),
                    QStringLiteral("μg/m3"),QStringLiteral("μg/m^3"),QStringLiteral("ug/m3"),QStringLiteral("ug/m^3"),
                    QStringLiteral("毫克/立方米"),QStringLiteral("微克/立方米")}
    };
    return forbidden[metric].contains(unit)
        ? error("此单位需要数值换算；本设置仅改标签，请用原生单位或其他标签。") : QString{};
}
inline QString label(Metric metric,const Choice &choice)
{
    const auto common=presets(metric);
    if (choice.selection==int(common.size()) && validateCustom(metric,choice.custom).isEmpty())
        return choice.custom.trimmed();
    return common.value(choice.selection,common.first());
}
inline QString key(Metric metric)
{
    static const std::array<QString,Count> keys{
        QStringLiteral("display/detectorUnits/temperature"),QStringLiteral("display/detectorUnits/smoke"),
        QStringLiteral("display/detectorUnits/co")};
    return keys[metric];
}
inline Units saved()
{
    const auto entries=LocalPreferences::readValues({key(Temperature),key(Smoke),key(Co)});
    Units result{};
    for (int i=0;i<Count;++i) {
        const auto metric=static_cast<Metric>(i);
        const auto entry=entries.value(key(metric)).toMap();
        bool numeric=false;
        int selection=entry.value(QStringLiteral("selection"),0).toInt(&numeric);
        // Keep stored temperature IDs stable: 0 and 1 mean Celsius, 2 is text, 3 is custom.
        if (metric==Temperature && selection>0) --selection;
        const auto custom=entry.value(QStringLiteral("custom")).toString();
        const bool validCustom=validateCustom(metric,custom).isEmpty();
        const int limit=int(presets(metric).size());
        if (numeric && selection>=0 && selection<=limit && (selection!=limit || validCustom))
            result[i]={selection,validCustom ? custom.trimmed() : QString{}};
    }
    return result;
}
inline QString appendPreferences(const Units &units, QVariantMap &values)
{
    for (int i=0;i<Count;++i) {
        const auto metric=static_cast<Metric>(i);
        const auto &entry=units[i];
        const int limit=int(presets(metric).size());
        if (entry.selection<0 || entry.selection>limit)
            return error("读数单位选项无效。");
        const auto invalid=validateCustom(metric,entry.custom);
        if (entry.selection==limit && !invalid.isEmpty())
            return invalid;
        values.insert(key(metric),QVariantMap{
            {QStringLiteral("selection"),metric==Temperature && entry.selection>0 ? entry.selection+1 : entry.selection},
            {QStringLiteral("custom"),invalid.isEmpty() ? entry.custom.trimmed() : QString{}}});
    }
    return {};
}
inline QString save(const Units &units)
{
    QVariantMap values;
    const auto errorText = appendPreferences(units, values);
    if (!errorText.isEmpty())
        return errorText;
    return LocalPreferences::saveValues(values) ? QString{} : error("无法保存探测器读数单位。");
}
inline QString formatNumber(double nativeValue)
{
    return QString::number(nativeValue,'f',1);
}
}
