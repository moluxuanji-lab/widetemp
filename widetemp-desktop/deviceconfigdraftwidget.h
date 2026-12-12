// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "maintenanceendpoint.h"

#include <QHostAddress>
#include <QWidget>

class DeviceConfigDraftWidget final : public QWidget {
public:
    explicit DeviceConfigDraftWidget(QWidget *parent = nullptr,
                                     QHostAddress address = {},
                                     quint16 port = 502);
};
