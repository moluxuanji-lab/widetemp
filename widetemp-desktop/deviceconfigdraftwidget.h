// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "maintenanceendpoint.h"
#include "modbussession.h"

#include <QHostAddress>
#include <QWidget>

class DeviceConfigDraftWidget final : public QWidget {
public:
    explicit DeviceConfigDraftWidget(QWidget *parent = nullptr,
                                     QHostAddress address = QHostAddress(QString::fromLatin1(WidetempMaintenance::Address)),
                                     quint16 port = 502);

private:
    ModbusSession m_session;
};
