// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdlib.h>
#include <setjmp.h>
#include "host.h"
#include "led.h"
#include "config_store_flashdb.h"

struct rt_mutex { bool held; };
typedef struct rt_mutex *rt_mutex_t;
static struct rt_mutex snapshots;
static unsigned posts, publications, live_requests;
static bool fail_setting_write, skip_read;
static unsigned fail_running, attempts;
static void (*during_failure)(void);
static jmp_buf idle;
typedef int32_t rt_int32_t;
enum { RT_TICK_PER_SECOND = 1000, RT_ETIMEOUT = 20 };
#define rt_tick_get() 42U
static int receive(int wait, unsigned *flags)
{
    if (posts) {
        *flags = posts;
        posts = 0;
        return RT_EOK;
    }
    if (wait < 0)
        longjmp(idle, 1);
    assert(wait == RT_TICK_PER_SECOND);
    return -RT_ETIMEOUT;
}
#define rt_event_recv(evt, mask, flags, wait, out) receive(wait, out)
static int take(rt_mutex_t lock, int wait)
{
    if (lock->held) {
        assert(!wait);
        return -RT_ERROR;
    }
    lock->held = true;
    return RT_EOK;
}

static fdb_err_t write_blob(fdb_kvdb_t db, const char *key, fdb_blob_t blob)
{
    assert(!snapshots.held);
    if (!strcmp(key, "kv_blob_running")) {
        ++attempts;
        if (fail_running) {
            --fail_running;
            if (during_failure)
                during_failure();
            return FDB_WRITE_ERR;
        }
    }
    if (fail_setting_write && strcmp(key, "kv_blob_setting") == 0)
        return FDB_WRITE_ERR;
    return fdb_kv_set_blob(db, key, blob);
}

#define RT_WAITING_FOREVER (-1)
/* RT-Thread drops the whole expression when RT_USING_DEBUG is disabled. */
#define RT_ASSERT(condition) ((void)0)
#define rt_mutex_init(...) RT_EOK
#define rt_mutex_take take
#define rt_mutex_release(lock) ((lock)->held = false)
#define rt_event_send(evt, flags) (posts |= (flags))
#define rt_memset memset
#define rt_memcmp memcmp
#define rt_memcpy memcpy
#define rt_strlen strlen
#define rt_strcmp strcmp
#define QEVT_INITIALIZER(sig) {sig}
#define rt_sprintf sprintf
#define rt_kprintf(...) ((void)0)
#define QTimeEvt_armX(...) ((void)0)
#define QF_PUBLISH(...) (++publications)
static void dispatch_live(QActive *ao, QEvt const *e);
#define QACTIVE_POST(ao, e, sender) dispatch_live(ao, e)
#define PARAS_PART_NAME "."
#define fdb_kv_set_blob write_blob
/* Simulate a port reporting success without transferring any bytes. */
#define fdb_blob_read(db, blob) (skip_read ? (blob)->size : fdb_blob_read(db, blob))
#include "paras.inc"

static Paras *const me = &paras_inst;
static void dispatch_live(QActive *ao, QEvt const *e)
{
    assert(ao == AO_Paras && (e->sig == PARAS_SET_REQ_SIG || e->sig == PARAS_RESET_SIG));
    assert(production_db_lock.held);
    ++live_requests;
    paras_active(me, e);
}

static int boot(void)
{
    if (me->db.parent.init_ok)
        assert(fdb_kvdb_deinit(&me->db) == FDB_NO_ERR);
    memset(me, 0, sizeof(*me));
    bool file = true;
    uint32_t sector = 4096, size = 16384;
    fdb_kvdb_control(&me->db, FDB_KVDB_CTRL_SET_SEC_SIZE, &sector);
    fdb_kvdb_control(&me->db, FDB_KVDB_CTRL_SET_MAX_SIZE, &size);
    fdb_kvdb_control(&me->db, FDB_KVDB_CTRL_SET_FILE_MODE, &file);
    posts = publications = live_requests = 0;
    int status = db_paras_init();
    if (!me->db.parent.init_ok) {
        fputs("FlashDB was not initialized with RT_ASSERT disabled\n", stderr);
        exit(EXIT_FAILURE);
    }
    return status;
}

static void save(const char *key, const void *data, size_t size)
{
    assert(fdb_write_kv_blob(me, key, data, size) == RT_EOK);
}

static void check_boot(void)
{
    fail_setting_write = true;
    assert(boot() != RT_EOK);
    assert(strcmp(fdb_kv_get(&me->db, KV_FIRST_NAME), "0") == 0);
    struct running prior = {.run_time = 700, .fault_time = 13, .reboot_times = 42};
    save(KV_RUNNING_BLOB_NAME, &prior, sizeof(prior));
    fail_setting_write = false;
    assert(boot() == RT_EOK);
    assert(me->running.run_time == 700 && me->running_ready && legacy_setting_ready);
    assert(strcmp(fdb_kv_get(&me->db, KV_FIRST_NAME), "1") == 0);

    // Old firmware could publish "complete" before the last record existed.
    me->setting.node = 'B';
    save(KV_SETTING_BLOB_NAME, &me->setting, sizeof(me->setting));
    assert(fdb_kv_del(&me->db, KV_RECORD_BLOB_NAME) == FDB_NO_ERR);
    assert(boot() == RT_EOK);
    assert(me->setting.node == 'B' && me->running.reboot_times == 42);
    assert(boot() == RT_EOK && me->setting.node == 'B');

    skip_read = true;
    assert(boot() != RT_EOK && !me->running_ready && !legacy_setting_ready);
    ConfigStore out;
    assert(paras_production_config_read(&out) == CONFIG_STORE_IO_ERROR);
    assert(paras_production_config_write(&config_store_default) == CONFIG_STORE_IO_ERROR);
    ++me->running.reboot_times;
    paras_flash_post_running(me);
    recover_running(me);
    assert(!wr_running_ready);
    skip_read = false;
    recover_running(me);
    assert(wr_running_ready && wr_running.reboot_times == 43);
    ++me->running.run_time;
    paras_flash_post_running(me);
    paras_flash_post_running(me);
    assert(me->running_ready && wr_running.run_time == 701 && wr_running.reboot_times == 43);
    assert(boot() == RT_EOK && me->setting.node == 'B' && me->running.run_time == 700);
}

static void check_replacement(void)
{
    unsigned char bad[sizeof(struct setting) + 1] = {0};
    for (size_t n = sizeof(bad) - 2; n <= sizeof(bad); n += 2) {
        save(KV_SETTING_BLOB_NAME, bad, n);
        assert(boot() != RT_EOK && !legacy_setting_ready && me->running_ready);
        struct fdb_kv kv;
        assert(fdb_kv_get_obj(&me->db, KV_SETTING_BLOB_NAME, &kv) && kv.value_len == n);
    }
    memset(bad, 0xff, sizeof(bad));
    save(KV_SETTING_BLOB_NAME, bad, sizeof(struct setting));
    assert(boot() != RT_EOK && !legacy_setting_ready);
    struct setting raw;
    struct fdb_blob blob;
    assert(fdb_kv_get_blob(&me->db, KV_SETTING_BLOB_NAME,
                           fdb_blob_make(&blob, &raw, sizeof(raw))) == sizeof(raw));
    assert(memcmp(&raw, bad, sizeof(raw)) == 0);
    ParasSetEvt req = {.super = {PARAS_SET_REQ_SIG}, .setting = me->setting};
    req.setting.node = 'B';
    for (unsigned flags = 0; flags < 255; ++flags) {
        req.change_flags = flags;
        paras_active(me, &req.super);
        assert(me->setting.node == 'A' && !posts && !publications);
    }
    req.change_flags = CFG_CHG_ALL;
    req.setting.tempAlarm = req.setting.tempWarn;
    paras_active(me, &req.super);
    assert(!posts && !publications);
    req.setting.tempAlarm = FIRE_LEVEL2_THRESH;
    paras_active(me, &req.super);
    assert(posts == PFLAG_SETTING && publications == 1 && !setting_baseline_ready());
    struct setting stale = wr_setting;
    req.setting.bright = 53;
    paras_active(me, &req.super);
    write_legacy_setting(me, &stale);
    assert(!setting_baseline_ready());
    skip_read = true;
    write_legacy_setting(me, &wr_setting);
    assert(!setting_baseline_ready());
    skip_read = false;
    write_legacy_setting(me, &wr_setting);
    assert(setting_baseline_ready());
    assert(boot() == RT_EOK && me->setting.node == 'B' && me->setting.bright == 53);
}

static void drain_worker(void)
{
    if (!setjmp(idle))
        paras_flash_thread_entry(me);
}

static void tick_during_write(void)
{
    ++me->running.run_time;
    paras_flash_post_running(me);
}

static void reset_during_write(void)
{
    paras_active(me, &(QEvt){PARAS_RESET_SIG});
}

static void check_retry(void)
{
    assert(boot() == RT_EOK);
    me->running.run_time = 456;
    attempts = 0;
    fail_running = 2;
    paras_flash_post_running(me);
    drain_worker();
    assert(attempts == 2 && wr_running_dirty);
    fail_running = 1;
    ++me->running.run_time;
    paras_flash_post_running(me);
    drain_worker();
    assert(attempts == 4 && !wr_running_dirty);
    assert(boot() == RT_EOK && me->running.run_time == 457);
    fail_running = 1;
    during_failure = tick_during_write;
    paras_flash_post_running(me);
    drain_worker();
    assert(!wr_running_dirty && boot() == RT_EOK && me->running.run_time == 458);
    fail_running = 1;
    during_failure = reset_during_write;
    paras_flash_post_running(me);
    drain_worker();
    during_failure = NULL;
    assert(!wr_running_dirty && boot() == RT_EOK && !me->running.run_time);
}

static void check_maintenance(void)
{
    struct setting saved = me->setting, bad;
    memset(&bad, 0xff, sizeof(bad));
    save(KV_SETTING_BLOB_NAME, &bad, sizeof(bad));
    uint8_t corrupt[CONFIG_STORE_RECORD_SIZE] = {0};
    save("cfg_v1_1", corrupt, sizeof(corrupt));
    assert(boot() != RT_EOK && !allow_full_replacement);
    assert(paras_production_config_write(&config_store_default) == CONFIG_STORE_IO_ERROR);
    assert(fdb_kv_del(&me->db, "cfg_v1_1") == FDB_NO_ERR);
    save(KV_FIRST_NAME, "0", 1);
    assert(boot() != RT_EOK && !allow_full_replacement);
    assert(paras_production_config_write(&config_store_default) == CONFIG_STORE_IO_ERROR);
    save(KV_FIRST_NAME, "1", 1);
    assert(boot() != RT_EOK && allow_full_replacement);
    ConfigStore next = config_store_default, out;
    assert(paras_production_config_read(&out) == CONFIG_STORE_IO_ERROR);
    next.brightness = 101;
    assert(paras_production_config_write(&next) == CONFIG_STORE_INVALID);
    next.brightness = 8;
    me->super.prio = 1;
    assert(shell_update(false, "bright", "8") == CONFIG_STORE_IO_ERROR);
    production_db_lock.held = true;
    assert(shell_update(false, "bright", "8") == CONFIG_STORE_BUSY);
    assert(paras_production_config_write(&next) == CONFIG_STORE_BUSY);
    production_db_lock.held = false;
    assert(paras_production_config_write(&next) == CONFIG_STORE_OK);
    assert(!legacy_setting_ready && setting_baseline_ready() && !allow_full_replacement);
    assert(me->setting.bright == 8 && publications == 1 && posts == 0);
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK && out.brightness == 8);
    assert(boot() != RT_EOK && setting_source == SETTING_PRODUCTION && me->setting.bright == 8);
    assert(!legacy_setting_ready && setting_baseline_ready());
    me->super.prio = 1;
    assert(shell_update(false, "bright", "65543") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "bright", "-1") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "warn", "120") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "node", "BA") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "dmask", "0x1f") == CONFIG_STORE_OK);
    assert(shell_update(false, "node", "b") == CONFIG_STORE_OK);
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK);
    assert(out.brightness == 8 && out.mask_lo == 31 && out.node == 'B');
    assert(boot() != RT_EOK && me->setting.node == 'B' && me->setting.detector_mask == 31);
    me->super.prio = 1;
    assert(shell_update(true, NULL, NULL) == CONFIG_STORE_OK);
    assert(posts == PFLAG_RESET_ALL && me->setting.node == 'A' && me->setting.bright == 7);
    drain_worker();
    assert(boot() != RT_EOK && me->setting.bright == 7 && !me->setting.detector_mask);
    assert(fdb_kv_del(&me->db, "cfg_v1_1") == FDB_NO_ERR);
    save(KV_SETTING_BLOB_NAME, &saved, sizeof(saved));
    assert(fdb_kv_del(&me->db, "cfg_v1_0") == FDB_NO_ERR);
    assert(boot() == RT_EOK);
}

static void check_production(void)
{
    ConfigStore next = config_store_default;
    assert(paras_production_config_write(&next) == CONFIG_STORE_OK);
    assert(boot() == RT_EOK && setting_source == SETTING_PRODUCTION);
    write_legacy_setting(me, &me->setting);
    struct setting saved;
    assert(fdb_read_kv_blob(me, KV_SETTING_BLOB_NAME, &saved, sizeof(saved)) == RT_EOK);
    assert(saved.node == 'B' && saved.bright == 53);
    uint8_t bad[CONFIG_STORE_RECORD_SIZE] = {0};
    save("cfg_v1_0", bad, sizeof(bad));
    save("cfg_v1_1", bad, sizeof(bad));
    assert(boot() == RT_EOK && setting_source == SETTING_RECOVERY);
    ParasSetEvt req = {.super = {PARAS_SET_REQ_SIG}, .setting = saved, .change_flags = CFG_CHG_ALL};
    paras_active(me, &req.super);
    paras_active(me, &(QEvt){PARAS_RESET_SIG});
    assert(!posts && !publications && me->setting.node == 'A');
}

/* Start in recovery with both slots damaged, as left by check_production.
 * Model an uncertain first save whose committed record becomes visible later. */
static void check_delayed_confirmation(void)
{
    ConfigStore next = config_store_default, out;
    next.brightness = 8;
    me->super.prio = 1;
    me->running.run_time = 456;
    assert(setting_source == SETTING_RECOVERY && !production_config_cache.persisted);
    config_store_cache_commit(&production_config_cache, CONFIG_STORE_IO_ERROR, &next);
    production_config_cache.verify_mask = 1;
    assert(paras_production_config_read(&out) == CONFIG_STORE_IO_ERROR);
    assert(paras_production_config_write(&next) == CONFIG_STORE_IO_ERROR);
    assert(!live_requests && !posts && !publications && setting_source == SETTING_RECOVERY);

    assert(config_store_flashdb_save_domain(&me->db, CONFIG_STORE_FLASHDB_PRODUCTION, &next)
           == CONFIG_STORE_OK);
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK && out.brightness == 8);
    assert(setting_source == SETTING_PRODUCTION && me->setting.bright == 8);
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK && out.brightness == 8);
    assert(live_requests == 1 && publications == 1 && !posts && me->running.run_time == 456);
    assert(shell_update(false, "bright", "9") == CONFIG_STORE_OK);
    assert(boot() == RT_EOK && me->setting.bright == 9);
}

int main(void)
{
#ifdef _WIN32
    assert(_set_fmode(_O_BINARY) == 0);
#endif
    paras_wlock = &snapshots;
    check_boot();
    check_retry();
    check_replacement();
    check_maintenance();
    check_production();
    check_delayed_confirmation();
    assert(!snapshots.held && !production_db_lock.held);
    assert(fdb_kvdb_deinit(&me->db) == FDB_NO_ERR);
}
