// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_CAN_RX_DIAG_H
#define WIDETEMP_CAN_RX_DIAG_H

/* One writer per instance (the receiving AO). Last bucket is unknown port. */
typedef struct {
    uint32_t type, length, unknown_port;
    rt_tick_t last_log;
    bool logged;
} CanRxDrops;

static inline bool can_rx_log_due(CanRxDrops *d, rt_tick_t now)
{
    if (!d->logged || (rt_tick_t)(now - d->last_log) >= 10U * RT_TICK_PER_SECOND) {
        d->logged = true;
        d->last_log = now;
        return true;
    }
    return false;
}

static inline void can_rx_drop_increment(uint32_t *counter)
{
    if (*counter != UINT32_MAX)
        ++*counter;
}

static inline void can_rx_reject(CanRxDrops drops[CAN_PORT_NUM + 1], const CanRxEvt *e)
{
    unsigned port = (unsigned)e->port;
    const bool known = port < CAN_PORT_NUM;
    CanRxDrops *d = &drops[known ? port : CAN_PORT_NUM];
    if (e->msg.ide != RT_CAN_EXTID || e->msg.rtr != RT_CAN_DTR)
        can_rx_drop_increment(&d->type);
    else
        can_rx_drop_increment(&d->length);
    if (can_rx_log_due(d, rt_tick_get())) {
        LOG_W("CAN%u RX reject len=%u ide=%u rtr=%u type=%u length=%u",
              known ? port + 1U : 0U, (unsigned)e->msg.len,
              (unsigned)e->msg.ide, (unsigned)e->msg.rtr,
              (unsigned)d->type, (unsigned)d->length);
    }
}

static inline void can_rx_reject_port(CanRxDrops drops[CAN_PORT_NUM + 1], const CanRxEvt *e)
{
    CanRxDrops *d = &drops[CAN_PORT_NUM];
    can_rx_drop_increment(&d->unknown_port);
    if (can_rx_log_due(d, rt_tick_get())) {
        LOG_W("CAN RX reject unknown port=%u len=%u ide=%u rtr=%u unknown=%u",
              (unsigned)e->port, (unsigned)e->msg.len,
              (unsigned)e->msg.ide, (unsigned)e->msg.rtr,
              (unsigned)d->unknown_port);
    }
}
#endif
