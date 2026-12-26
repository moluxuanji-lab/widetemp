// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>
#include <QWidget>

class ModbusMonitor;

class DeviceConfigDraftWidget final : public QWidget {
public:
    explicit DeviceConfigDraftWidget(ModbusMonitor &connection, QWidget *parent = nullptr);
    void setConnected(bool online);

private:
    bool m_connected = false;
    bool m_busy = false;
    bool m_verified = false;
    quint64 m_epoch = 0;
    std::function<void()> syncControls;
};
