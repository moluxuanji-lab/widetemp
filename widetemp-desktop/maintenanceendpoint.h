// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_MAINTENANCEENDPOINT_H
#define WIDETEMP_MAINTENANCEENDPOINT_H

#include "localpreferences.h"
#include <QCoreApplication>
#include <QHostAddress>
#include <QRegularExpression>

namespace WidetempMaintenance {
inline constexpr char Address[]="192.168.123.100";
inline constexpr char AddressKey[]="network/maintenanceTargetIp";

inline QHostAddress parseAddress(const QString &input)
{
    static const QRegularExpression dotted(QStringLiteral(R"(^(0|[1-9][0-9]{0,2})(\.(0|[1-9][0-9]{0,2})){3}$)"));
    const auto value=input.trimmed();
    if (!dotted.match(value).hasMatch())
        return {};
    const QHostAddress address(value);
    if (address.protocol()!=QAbstractSocket::IPv4Protocol)
        return {};
    const auto first=address.toIPv4Address()>>24;
    return first>0 && first<224 ? address : QHostAddress{};
}

inline QHostAddress savedAddress()
{
    const auto address=parseAddress(LocalPreferences::readValue(QString::fromLatin1(AddressKey)).toString());
    return address.isNull() ? QHostAddress(QString::fromLatin1(Address)) : address;
}

inline QString saveAddress(const QString &input)
{
    const auto address=parseAddress(input);
    if (address.isNull())
        return QCoreApplication::translate("MaintenanceEndpoint","请输入有效的 IPv4 单播地址。");
    return LocalPreferences::saveValues({{QString::fromLatin1(AddressKey),address.toString()}}) ? QString{}
        : QCoreApplication::translate("MaintenanceEndpoint","无法保存维护目标 IP。");
}
}
#endif
