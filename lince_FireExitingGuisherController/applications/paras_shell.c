// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * MSH shell commands for parameter inspection and maintenance updates.
 * Extracted from paras.c to keep the QP state machine and flash worker focused.
 */

#include <rtthread.h>
#include <stdbool.h>
#include <stdint.h>
#include "config.h"
#include "paras_internal.h"

#define PARAS_USING_MSH
#if defined(FINSH_USING_MSH) && defined(PARAS_USING_MSH)

static void fmt_time(rt_uint64_t mins, char *buf, size_t len)
{
    rt_uint32_t d = (rt_uint32_t)(mins / 1440);
    rt_uint32_t h = (rt_uint32_t)((mins % 1440) / 60);
    rt_uint32_t m = (rt_uint32_t)(mins % 60);
    rt_snprintf(buf, len, "%ud%02u:%02u", (unsigned)d, (unsigned)h, (unsigned)m);
}

static void paras_cmd_status(void)
{
    char run_str[16], flt_str[16];
    ParasStatusSnapshot snap;
    if (!paras_get_status_snapshot(&snap)) {
        rt_kprintf("Paras snapshot unavailable\n");
        return;
    }
    if (!snap.running_ready)
        rt_kprintf("Running history unavailable; counters are this boot only.\n");
    fmt_time(snap.run_time, run_str, sizeof(run_str));
    fmt_time(snap.fault_time, flt_str, sizeof(flt_str));

    rt_uint32_t rate = (snap.run_time > 0) ?
        (rt_uint32_t)((snap.fault_time * 10000ULL) / snap.run_time) : 0;

    rt_kprintf("\n[Paras] %s @ %s\n", snap.name, snap.local);
    rt_kprintf("Node:%c Cab:%u Reboot:%u Bright:%u%%\n",
               snap.node ? (char)snap.node : '?',
               (unsigned)snap.cabinet_id,
               (unsigned)snap.reboot_times,
               (unsigned)snap.bright);
    rt_kprintf("Run:%-10s Flt:%-10s Rate:%u.%02u%%\n",
               run_str, flt_str,
               (unsigned)(rate / 100), (unsigned)(rate % 100));
    rt_kprintf("Smoke:%-4u Warn:%-3uC Alarm:%-3uC\n",
               (unsigned)snap.smokepre,
               (unsigned)snap.tempWarn,
               (unsigned)snap.tempAlarm);
    rt_kprintf("Det:0x%08X Bms:0x%08X\n",
               (unsigned)snap.detector_mask,
               (unsigned)snap.bms_mask);
}

/* Accept decimal and 0x-prefixed values. Reject overflow before narrowing. */
static bool parse_setting_word(const char *text, uint16_t *out)
{
    unsigned base = 10, value = 0;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text += 2;
    }
    if (!*text)
        return false;
    for (; *text; ++text) {
        unsigned digit;
        if (*text >= '0' && *text <= '9')
            digit = *text - '0';
        else if (*text >= 'A' && *text <= 'F')
            digit = *text - 'A' + 10;
        else if (*text >= 'a' && *text <= 'f')
            digit = *text - 'a' + 10;
        else
            return false;
        if (digit >= base || value > (UINT16_MAX - digit) / base)
            return false;
        value = value * base + digit;
    }
    *out = (uint16_t)value;
    return true;
}

static bool edit_setting(ConfigStore *cfg, const char *key, const char *text)
{
    if (!rt_strcmp(key, "node")) {
        if (!*text || text[1])
            return false;
        cfg->node = *text == 'a' ? 'A' : *text == 'b' ? 'B' : (uint8_t)*text;
        return cfg->node == 'A' || cfg->node == 'B';
    }
    uint16_t value;
    if (!parse_setting_word(text, &value))
        return false;
    if (!rt_strcmp(key, "smoke"))        cfg->smoke = value;
    else if (!rt_strcmp(key, "warn"))    cfg->warn = value;
    else if (!rt_strcmp(key, "alarm"))   cfg->alarm = value;
    else if (!rt_strcmp(key, "dmask"))   cfg->mask_lo = value;
    else if (!rt_strcmp(key, "bmask"))   cfg->bms_mask = value;
    else if (!rt_strcmp(key, "bright"))  cfg->brightness = value;
    else if (!rt_strcmp(key, "cabinet")) cfg->cabinet = value;
    else return false;
    return true;
}

static ConfigStoreResult shell_update(bool reset, const char *key, const char *text)
{
    return paras_shell_commit(reset, edit_setting, key, text);
}

static void paras(int argc, char **argv)
{
    if (argc < 2) {
        paras_cmd_status();
        return;
    }

    const char *cmd = argv[1];
    const bool reset = !rt_strcmp(cmd, "reset");
    if ((reset && argc == 2) || (!rt_strcmp(cmd, "set") && argc == 4)) {
        /* FlashDB compaction can take many seconds. Run it at the storage
         * thread priority so lower-priority AOs keep draining their queues
         * instead of overflowing while the shell thread is busy. */
        rt_thread_t self = rt_thread_self();
        rt_uint8_t saved_prio = self != RT_NULL ? self->current_priority : 0U;
        rt_uint8_t storage_prio = (rt_uint8_t)FLASH_MODBUS_THREAD_PRIORITY;
        if (self != RT_NULL && saved_prio < storage_prio)
            rt_thread_control(self, RT_THREAD_CTRL_CHANGE_PRIORITY, &storage_prio);
        const ConfigStoreResult result = reset ? shell_update(true, RT_NULL, RT_NULL)
                                               : shell_update(false, argv[2], argv[3]);
        if (self != RT_NULL && saved_prio < storage_prio)
            rt_thread_control(self, RT_THREAD_CTRL_CHANGE_PRIORITY, &saved_prio);
        if (result == CONFIG_STORE_OK)
            rt_kprintf(reset ? "Defaults saved; record and history reset posted.\n"
                             : "Configuration saved; live update posted.\n");
        else if (result == CONFIG_STORE_BUSY)
            rt_kprintf("Database busy; retry later.\n");
        else if (result == CONFIG_STORE_INVALID)
            rt_kprintf("Invalid key, value or parameter combination.\n");
        else
            rt_kprintf("No trusted config or save failed; check maintenance readback.\n");
    } else if (!rt_strcmp(cmd, "help") || !rt_strcmp(cmd, "?") ||
               !rt_strcmp(cmd, "set") || reset) {
        rt_kprintf("paras                 - status\n");
        rt_kprintf("paras set <key> <val> - smoke warn alarm dmask bmask bright cabinet node\n");
        rt_kprintf("paras reset           - factory defaults, reset record and running history\n");
    } else {
        rt_kprintf("Unknown: %s (paras help)\n", cmd);
    }
}
MSH_CMD_EXPORT(paras, Paras <help>);

#endif /* FINSH_USING_MSH && PARAS_USING_MSH */
