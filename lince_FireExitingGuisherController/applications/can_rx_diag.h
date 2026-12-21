// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_CAN_RX_DIAG_H
#define WIDETEMP_CAN_RX_DIAG_H

/* One writer per instance (the receiving AO). Last bucket is unknown port. */
typedef struct {
    uint32_t type, length;
    rt_tick_t last_log;
    bool logged;
} CanRxDrops;

static inline void can_rx_reject(CanRxDrops drops[CAN_PORT_NUM + 1], const CanRxEvt *e)
{
    unsigned port = (unsigned)e->port;
    CanRxDrops *d = &drops[port < CAN_PORT_NUM ? port : CAN_PORT_NUM];
    if (e->msg.ide != RT_CAN_EXTID || e->msg.rtr != RT_CAN_DTR)
        ++d->type;
    else
        ++d->length;
    const rt_tick_t now = rt_tick_get();
    if (!d->logged || (rt_tick_t)(now - d->last_log) >= 10U * RT_TICK_PER_SECOND) {
        d->logged = true;
        d->last_log = now;
        LOG_W("RX drops CAN%u type=%u length=%u", port < CAN_PORT_NUM ? port + 1U : 0U,
              (unsigned)d->type, (unsigned)d->length);
    }
}
#endif
