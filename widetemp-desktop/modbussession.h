// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHostAddress>
#include <QPair>
#include <QSet>
#include <optional>

// Used only by the two GUI-thread Modbus pages. A reconnect still owns the
// original endpoint; switching tabs is not a request to stop monitoring.
class ModbusSession final
{
    using Target = QPair<QHostAddress, quint16>;
    inline static QSet<Target> active;
    std::optional<Target> held;

public:
    ModbusSession() = default;
    ModbusSession(const ModbusSession &) = delete;
    ModbusSession &operator=(const ModbusSession &) = delete;
    ~ModbusSession() { release(); }

    static bool busy(const QHostAddress &address, quint16 port)
    {
        return active.contains({address, port});
    }

    bool tryAcquire(const QHostAddress &address, quint16 port)
    {
        if (held || busy(address, port))
            return false;
        held.emplace(address, port);
        active.insert(*held);
        return true;
    }

    void release()
    {
        if (held) {
            active.remove(*held);
            held.reset();
        }
    }
};
