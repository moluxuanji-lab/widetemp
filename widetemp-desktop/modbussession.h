// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHostAddress>
#include <QPair>
#include <QSet>
#include <QTcpSocket>
#include <functional>
#include <optional>

// A single configuration exchange owns the stream through FC16 and its FC03 readback.
struct ModbusConfigExchange {
    std::function<void()> begin, receive, failed;
};

class ModbusMonitor {
public:
    virtual bool canConfigure() const = 0;
    virtual QTcpSocket *configSocket() = 0;
    virtual quint16 nextTransaction() = 0;
    virtual void submitConfig(QObject *context, ModbusConfigExchange exchange) = 0;
    virtual void finishConfig(bool synchronized) = 0;
protected:
    ~ModbusMonitor() = default;
};

// GUI-thread endpoint guard. A reconnect still owns the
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
