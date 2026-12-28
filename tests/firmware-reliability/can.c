// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.h"
#include "canbus.h"
#include "bms.h"
#include "bms_codec.h"
#include "bms_detector_cache.h"
#include "detector.h"
#include "modbus_detector_telemetry.h"
#include <time.h>
#include <stdarg.h>

typedef int rt_base_t, rt_slist_t;
typedef size_t rt_size_t;
typedef void *rt_device_t;
enum { RT_CAN_EXTID = 1, RT_CAN_DTR = 0 };
static int irq;
static rt_base_t rt_hw_interrupt_disable(void) { return irq++; }
static void rt_hw_interrupt_enable(int level) { assert(--irq == level); }
static ModbusDetectorState modbus_detectors[DETECTOR_DEF_NUM];
static rt_tick_t now;
static unsigned publications;
static rt_tick_t rt_tick_get(void) { return now; }
static unsigned bmsUploads;
static uint8_t bmsUpload[8];
#define QACTIVE_POST(ao, event, margin) do { \
    const CanTxEvt *tx = (const CanTxEvt *)(event); \
    memcpy(bmsUpload, tx->msg.data, sizeof(bmsUpload)); \
    ++bmsUploads; \
} while (0)
#define rt_tick_from_millisecond(ms) (ms)
#define rt_memcpy memcpy
#define DETECTOR_OFFLINE_MS (DETECTOR_REQ_INTERVAL_MS * DETECTOR_DEF_NUM * 3U)
#define QACTIVE_PUBLISH(...) (++publications)
#define QTimeEvt_disarm(...) ((void)0)
#define Detector_evaluateFireCondition(...) ((void)0)
#define Detector_publishStatusIfChanged(me, idx) \
    ((me)->detectors[idx].isOnline = \
        ((me)->detectors[idx].lastRxTickPort1 != 0U || (me)->detectors[idx].lastRxTickPort2 != 0U))
#define BMS_publishStatusIfChanged(...) ((void)0)
#define BMS_evaluateFireCondition(...) ((void)0)

static const QEvt *queue[CAN_DEF_QUEUE_SIZE];
static unsigned count, drains[CAN_PORT_NUM];
static bool reenter;
static bool post(const QEvt *e, unsigned margin)
{
    assert(irq && !margin && e->sig == CAN_CB_SIG);
    if (count == CAN_DEF_QUEUE_SIZE)
        return false;
    queue[count++] = e;
    return true;
}

static void drain(CanPort port);
#define QEVT_INITIALIZER(sig) {sig}
#define QACTIVE_POST_X(ao, e, margin, sender) post(e, margin)
#define process_recv(me, port) drain(port)
#define process_send(...) ((void)0)
#define process_register(...) ((void)0)
#define process_unregister(...) ((void)0)
#define process_cfg_baud(...) ((void)0)
#define process_cfg_mode(...) ((void)0)
#define process_cfg_filter(...) ((void)0)
#define process_status_req(...) ((void)0)
#define RT_TICK_PER_SECOND 1000
static unsigned warnings;
static char last_log[160];
static void capture_log(const char *fmt, ...)
{
    va_list ap;
    ++warnings;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof(last_log), fmt, ap);
    va_end(ap);
}
#undef LOG_W
#define LOG_W(...) capture_log(__VA_ARGS__)
#include "can_rx_diag.h"
#undef LOG_W
#define LOG_W(...) ((void)0)
#undef LOG_E
#define LOG_E(...) ((void)sizeof(printf(__VA_ARGS__)))
#include "can.inc"

static void notify(CanPort port)
{
    assert(canbus_rx_callback(Canbus_inst.ports[port].dev, 1) == RT_EOK);
    assert(!irq);
}

static void drain(CanPort port)
{
    assert(!irq);
    ++drains[port];
    if (reenter) {
        reenter = false;
        notify(port);
    }
}

static void dispatch(void)
{
    assert(count);
    const QEvt *e = queue[0];
    --count;
    memmove(queue, queue + 1, count * sizeof(*queue));
    assert(Canbus_active(&Canbus_inst, e) == Q_HANDLED() && !irq);
}

static void check_mailbox(void)
{
    int devices[3];
    for (int i = 0; i < CAN_PORT_NUM; ++i)
        Canbus_inst.ports[i].dev = &devices[i];
    assert(canbus_rx_callback(&devices[0], 1) != RT_EOK);
    Canbus_inst.super.prio = 1;
    assert(canbus_rx_callback(&devices[2], 1) != RT_EOK);
    for (int i = 0; i < 1000; ++i)
        notify(i % CAN_PORT_NUM);
    assert(count == 2);
    reenter = true;
    dispatch();
    assert(drains[0] == 1 && !drains[1] && count == 2);
    dispatch();
    dispatch();
    assert(!count && drains[0] == 2 && drains[1] == 1);

    // Only port 1 fits. The other port must recover on the first ordinary event.
    const QEvt tx = {CAN_TX_SIG};
    while (count < CAN_DEF_QUEUE_SIZE - 1)
        queue[count++] = &tx;
    notify(CAN_PORT_1);
    notify(CAN_PORT_2);
    notify(CAN_PORT_2);
    assert(count == CAN_DEF_QUEUE_SIZE);
    dispatch();
    assert(drains[0] == 2 && drains[1] == 2);
    while (count)
        dispatch();
    assert(drains[0] == 3 && drains[1] == 2);
    assert(!Canbus_inst.rx_pending && !Canbus_inst.rx_notified);
}

static void check_frames(void)
{
    for (int len = 0; len <= 15; ++len) {
        for (int flags = 0; flags < 4; ++flags) {
            Detector d = {.isAwaitingAck = 1, .hasRetried = 1};
            BMS b = {0};
            memset(modbus_detectors, 0, sizeof(modbus_detectors));
            publications = 0;
            now = 100;
            CanRxEvt e = {.port = CAN_PORT_2, .msg = {
                .id = CAN_ID_DETECTOR_RSP(1), .len = len, .ide = flags & 1, .rtr = flags >> 1,
                .data = {8, 0, 0, 80, 0, 0, 20, 108}}};
            Detector_processRx(&d, &e);
            bool valid = flags == 1 && (len == 7 || len == 8);
            assert(d.detectors[0].lastRxTickPort2 == (valid ? now : 0));
            assert(!d.detectors[0].lastRxTickPort1);
            assert(d.isAwaitingAck == !valid && d.hasRetried == !valid);
            assert(modbus_detectors[0].live_ports == (valid ? 2 : 0));
            assert(modbus_detectors[0].reading.temperature_c == (valid ? 24 : 0));
            assert(publications == (unsigned)valid);

            e.msg.id = BMS_CAN_ID_TEMP;
            publications = 0;
            BMS_processRx(&b, &e);
            valid = flags == 1 && len == 8;
            assert(b.lastRxTick == (valid ? now : 0) && !b.hasChecksumErr);
            assert(b.temperature == (valid ? 40 : 0) && publications == (unsigned)valid);
        }
    }
    assert(warnings == 2);
    assert(!strcmp(last_log, "CAN2 RX reject len=0 ide=0 rtr=0 type=1 length=0"));
    assert(detector_drops[1].type == 48 && detector_drops[1].length == 14);
    assert(bms_drops[1].type == 48 && bms_drops[1].length == 15);
    assert(!detector_drops[0].type && !bms_drops[0].length);
    now += 10 * RT_TICK_PER_SECOND;
    can_rx_reject(detector_drops, &(CanRxEvt){.port = CAN_PORT_2});
    assert(warnings == 3 && detector_drops[1].type == 49);
    assert(!strcmp(last_log, "CAN2 RX reject len=0 ide=0 rtr=0 type=49 length=14"));
    Detector d = {.isAwaitingAck = 1};
    CanRxEvt e = {.port = CAN_PORT_ALL, .msg = {.id = CAN_ID_DETECTOR_RSP(1), .ide = 1, .len = 8}};
    Detector_processRx(&d, &e);
    assert(d.isAwaitingAck && !modbus_detectors[0].has_sample);
    assert(warnings == 4 && detector_drops[CAN_PORT_NUM].unknown_port == 1);
    assert(!strcmp(last_log, "CAN RX reject unknown port=255 len=8 ide=1 rtr=0 unknown=1"));
    Detector_processRx(&d, &e);
    assert(warnings == 4 && detector_drops[CAN_PORT_NUM].unknown_port == 2);
    now += 10 * RT_TICK_PER_SECOND;
    e.port = CAN_PORT_1;
    e.msg.len = 6;
    Detector_processRx(&d, &e);
    assert(warnings == 5 && !strcmp(last_log, "CAN1 RX reject len=6 ide=1 rtr=0 type=0 length=1"));
    e.msg.len = 8;
    e.port = CAN_PORT_ALL;
    Detector_processRx(&d, &e);
    assert(warnings == 6 && !strcmp(last_log, "CAN RX reject unknown port=255 len=8 ide=1 rtr=0 unknown=3"));
    assert(d.isAwaitingAck && !modbus_detectors[0].has_sample);
    e.port = CAN_PORT_1;
    Detector_processRx(&d, &e);
    assert(!d.isAwaitingAck && modbus_detectors[0].live_ports == 1);
    BMS b = {0};
    e.port = CAN_PORT_2;
    e.msg.id = BMS_CAN_ID_TIME;
    e.msg.data[0] = 7;
    BMS_processRx(&b, &e);
    assert(!b.lastRxTick && b.hasChecksumErr);
    memcpy(e.msg.data, (uint8_t[]){7, 234, 12, 1, 12, 0, 0, 10}, 8);
    BMS_processRx(&b, &e);
    assert(b.lastRxTick == now && !b.hasChecksumErr && b.unixTime);

    /* Saturation: malformed-frame drop counters never wrap back to zero. */
    detector_drops[1].length = UINT32_MAX;
    detector_drops[1].type = UINT32_MAX;
    detector_drops[CAN_PORT_NUM].unknown_port = UINT32_MAX;
    e.port = CAN_PORT_2;
    e.msg.ide = RT_CAN_EXTID;
    e.msg.rtr = RT_CAN_DTR;
    e.msg.len = 8;
    can_rx_reject(detector_drops, &e);
    assert(detector_drops[1].length == UINT32_MAX);
    e.msg.ide = 0;
    can_rx_reject(detector_drops, &e);
    assert(detector_drops[1].type == UINT32_MAX);
    e.port = CAN_PORT_ALL;
    can_rx_reject_port(detector_drops, &e);
    assert(detector_drops[CAN_PORT_NUM].unknown_port == UINT32_MAX);
}

static void check_unmasked_zero_sample(void)
{
    Detector d = {0};
    memset(modbus_detectors, 0, sizeof(modbus_detectors));
    d.isSettingValid = RT_TRUE;
    d.currentSetting.reserved9 = DETECTOR_COUNT_TAG + 1U;
    d.detectors[1].temperature = 34;
    d.detectors[1].smoke = 99U;
    d.detectors[1].co = 42U;
    d.detectors[1].lastRxTickPort2 = 1U;
    d.detectors[1].isOnline = RT_TRUE;

    Detector_processMask(&d, 1U);
    assert(d.detectors[1].isMasked);
    assert(!d.detectors[1].temperature && !d.detectors[1].smoke && !d.detectors[1].co);
    assert(!d.detectors[1].isOnline);

    d.currentSetting.reserved9 = DETECTOR_COUNT_TAG + 2U;
    Detector_processMask(&d, 1U);
    assert(!d.detectors[1].isMasked && !d.detectors[1].isOnline);

    publications = 0;
    CanRxEvt e = {.port = CAN_PORT_2, .msg = {
        .id = CAN_ID_DETECTOR_RSP(2), .ide = RT_CAN_EXTID, .len = 8U,
        .data = {0, 0, 0, 50, 0, 0, 0, 0}}};
    Detector_processRx(&d, &e);
    assert(publications == 1U);
    assert(d.detectors[1].isOnline);
    assert(!d.detectors[1].temperature && !d.detectors[1].smoke && !d.detectors[1].co);
    assert(modbus_detectors[1].has_sample);
    assert(modbus_detectors[1].reading.temperature_c == 0);

    Detector_processRx(&d, &e);
    assert(publications == 1U);
}

static void check_bms_frame_validation(void)
{
    BMS b = {0};
    now = 1000U;
    CanRxEvt e = {.port = CAN_PORT_2, .msg = {
        .id = BMS_CAN_ID_TEMP, .ide = RT_CAN_EXTID, .len = 8U,
        .data = {0, 1, 2, 240, 0, 0, 0, 0}}};
    e.msg.data[7] = bms_codec_checksum(e.msg.data, 7U);
    BMS_processRx(&b, &e);
    assert(b.temperature == 200 && b.lastRxTick == now);

    /* Invalid temperature is a live frame: discard stale temperature and
     * pending confirmation, but preserve confirmed/latched alarm levels. */
    b.alarmLevel = ALARM_L1;
    b.pendingL1 = 1U;
    b.txFireLevel = ALARM_L2;
    now = 2000U;
    e.msg.data[3] = 241U;
    e.msg.data[7] = bms_codec_checksum(e.msg.data, 7U);
    publications = 0U;
    BMS_processRx(&b, &e);
    assert(b.lastRxTick == now && !b.temperature);
    assert(!b.pendingL1 && !b.pendingL2);
    assert(b.alarmLevel == ALARM_L1 && b.txFireLevel == ALARM_L2);
    assert(publications == 0U);

    e.msg.id = BMS_CAN_ID_TIME;
    memcpy(e.msg.data, (uint8_t[]){7, 234, 12, 1, 12, 0, 0, 0}, 8U);
    e.msg.data[7] = bms_codec_checksum(e.msg.data, 7U);
    BMS_processRx(&b, &e);
    const uint32_t validTime = b.unixTime;
    assert(validTime != 0U);

    /* mktime would normalize February 30; validation must retain last time. */
    memcpy(e.msg.data, (uint8_t[]){7, 234, 2, 30, 12, 0, 0, 0}, 8U);
    e.msg.data[7] = bms_codec_checksum(e.msg.data, 7U);
    publications = 0U;
    BMS_processRx(&b, &e);
    assert(b.unixTime == validTime && publications == 0U);

    memcpy(e.msg.data, (uint8_t[]){7, 234, 12, 1, 25, 0, 0, 0}, 8U);
    e.msg.data[7] = bms_codec_checksum(e.msg.data, 7U);
    BMS_processRx(&b, &e);
    assert(b.unixTime == validTime && publications == 0U);
}

static void check_detector_installation_lifecycle(void)
{
    Detector d = {0};
    memset(modbus_detectors, 0, sizeof(modbus_detectors));
    now = 100U;
    d.isSettingValid = RT_TRUE;
    d.currentSetting.reserved9 = DETECTOR_COUNT_TAG + 8U;
    d.currentSetting.detector_mask = 1UL << 4U;
    d.detectors[2].alarmLevel = ALARM_L1;
    for (int i = 0; i < 8; ++i) {
        const ModbusDetectorReading reading = {20, 5, 10, 0};
        modbus_detector_note_reply(&modbus_detectors[i], 0U, now, &reading);
    }
    for (int i = 0; i < 8; ++i)
        Detector_processMask(&d, (uint8_t)i);

    installed_count = 2U;
    d.currentSetting.reserved9 = DETECTOR_COUNT_TAG + 2U;
    for (int i = 0; i < 8; ++i)
        Detector_processMask(&d, (uint8_t)i);
    ModbusDetectorSnapshot snapshot;
    Detector_getModbusSnapshot(&snapshot);
    assert(snapshot.count == 3U);
    assert(!d.detectors[2].isMasked && (snapshot.detectors[2].flags & MODBUS_DETECTOR_ONLINE));
    for (int i = 3; i < 8; ++i)
        assert(d.detectors[i].isMasked);

    d.detectors[2].alarmLevel = ALARM_NORM;
    Detector_processMask(&d, 2U);
    Detector_getModbusSnapshot(&snapshot);
    assert(snapshot.count == 2U && d.detectors[2].isMasked);

    installed_count = 8U;
    d.currentSetting.reserved9 = DETECTOR_COUNT_TAG + 8U;
    for (int i = 0; i < 8; ++i)
        Detector_processMask(&d, (uint8_t)i);
    Detector_getModbusSnapshot(&snapshot);
    assert(snapshot.count == 8U);
    assert(!d.detectors[2].isMasked && d.detectors[4].isMasked);
    assert((snapshot.detectors[4].flags & MODBUS_DETECTOR_MASKED));
}

static void check_bms_detector_upload_semantics(void)
{
    BMS b = {0};
    b.isInit = 1U;
    bms_detector_status(&b.detCache[1], 0U, 1U, ALARM_L2, 0x0EU);
    bms_detector_status(&b.detCache[1], 1U, 0U, 0U, 0U);
    BMS_updateDetectorSummary(&b);
    assert(!b.txAnyFltSmoke && !b.txAnyFltCo && !b.txAnyFltTemp && !b.txAnyDetOffline);

    b.txDetectorIndex = 1U;
    bmsUploads = 0U;
    for (unsigned i = 0; i < DETECTOR_DEF_NUM; ++i) {
        memset(bmsUpload, 0xFF, sizeof(bmsUpload));
        BMS_processPollTx(&b);
        const unsigned idx = (i + 1U) % DETECTOR_DEF_NUM;
        assert(bmsUpload[0] == (uint8_t)(idx + 1U));
        const bool masked = idx == 1U;
        assert(bmsUpload[3] == 0U && bmsUpload[4] == 0U);
        assert(!(bmsUpload[7] & 0x1EU));
        assert(((bmsUpload[7] & 0x40U) != 0U) == masked);
        assert(((bmsUpload[7] & 0x20U) != 0U) == masked);
        assert(!(bmsUpload[2] & 0x20U));
    }
    assert(bmsUploads == DETECTOR_DEF_NUM && b.txDetectorIndex == 1U);

    bms_detector_status(&b.detCache[2], 0U, 0U, 0U, 0U);
    BMS_updateDetectorSummary(&b);
    assert(b.txAnyDetOffline);
    b.txDetectorIndex = 1U;
    BMS_processPollTx(&b);
    assert(!(bmsUpload[7] & 0x10U) && (bmsUpload[2] & 0x20U));
}

int main(void)
{
    check_mailbox();
    check_frames();
    check_unmasked_zero_sample();
    check_bms_frame_validation();
    check_detector_installation_lifecycle();
    check_bms_detector_upload_semantics();
    assert(!irq);
}
