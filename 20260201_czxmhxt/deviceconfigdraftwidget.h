// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHostAddress>
#include <QWidget>

class DeviceConfigDraftWidget final : public QWidget {
public:
    explicit DeviceConfigDraftWidget(QWidget *parent = nullptr,
                                     QHostAddress address = QHostAddress(QStringLiteral("192.168.123.100")),
                                     quint16 port = 502);
};
