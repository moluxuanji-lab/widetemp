/* Application-level ulog barrier protocol. No RT-Thread internals are modified. */
#ifndef APP_LOG_CONTROL_H
#define APP_LOG_CONTROL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Raw records bypass ulog filters and its ordinary ring-block buffer. A
 * complete token, including its NUL delimiter, is required; a short write
 * to the raw ring must never acknowledge a request. */
#define APP_LOG_CONTROL_SIZE 16U
static inline void app_log_control_encode(char out[APP_LOG_CONTROL_SIZE],
                                          uint32_t ticket, unsigned phase)
{
    const char hex[] = "0123456789ABCDEF";
    out[0] = '\x1e';
    out[1] = 'W';
    out[2] = 'T';
    out[3] = 'F';
    out[4] = 'L';
    for (unsigned i = 0; i < 8U; ++i)
        out[5U + i] = hex[(ticket >> (28U - 4U * i)) & 0xFU];
    out[13] = (char)('0' + phase);
    out[14] = '\x1f';
    out[15] = '\0';
}

static inline bool app_log_control_prefix(const char *log, size_t len)
{
    return len >= 5U && log[0] == '\x1e' && log[1] == 'W' &&
           log[2] == 'T' && log[3] == 'F' && log[4] == 'L';
}

static inline bool app_log_control_decode(const char *log, size_t len,
                                          uint32_t *ticket, unsigned *phase)
{
    if (len < APP_LOG_CONTROL_SIZE ||
        !app_log_control_prefix(log, len) || log[14] != '\x1f' || log[15] != '\0' ||
        (log[13] != '1' && log[13] != '2'))
        return false;
    uint32_t n = 0;
    for (unsigned i = 5U; i < 13U; ++i) {
        unsigned v;
        if (log[i] >= '0' && log[i] <= '9')
            v = (unsigned)(log[i] - '0');
        else if (log[i] >= 'A' && log[i] <= 'F')
            v = (unsigned)(log[i] - 'A') + 10U;
        else
            return false;
        n = (n << 4) | v;
    }
    if (n == 0U)
        return false;
    *ticket = n;
    *phase = (unsigned)(log[13] - '0');
    return true;
}

/* The caller serializes requests; the ulog backend must match both
 * ticket and phase, including after any potentially blocking file I/O.
 * Phase 1 is acknowledged from the raw drain after ulog_async has copied
 * the current raw chunk out of async_rb, so even if rt_sem_release() lets
 * a higher-priority caller enqueue phase 2 before that callback returns,
 * phase 2 lands in a subsequent async_rb drain preceded by the next
 * ordinary-log drain. That ordinary drain includes everything queued
 * before phase 1 even if phase 1 raced the end of the first drain. */
typedef struct {
    uint32_t ticket;
    unsigned phase;
    bool acknowledged;
} AppLogControl;

static inline bool app_log_control_matches(const volatile AppLogControl *state,
                                             uint32_t ticket, unsigned phase)
{
    return state->ticket == ticket && state->phase == phase && !state->acknowledged;
}

#endif
