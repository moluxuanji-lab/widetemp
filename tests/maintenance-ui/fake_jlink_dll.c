// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define SHIM_EXPORT __declspec(dllexport)
#else
#define SHIM_EXPORT __attribute__((visibility("default")))
#endif

typedef struct {
    uint32_t serialNumber;
    uint32_t connection;
    uint32_t usbAddr;
    uint8_t ipAddr[16];
    int32_t time;
    uint64_t timeUs;
    uint32_t hwVersion;
    uint8_t macAddr[6];
    char product[32];
    char nickName[32];
    char fwString[112];
    char isDhcpAssignedIp;
    char isDhcpAssignedIpIsValid;
    char numIpConnectionsIsValid;
    uint8_t padding[34];
} ShimEmuConnectInfo;

typedef struct {
    uint16_t vTarget;
    uint8_t tck;
    uint8_t tdi;
    uint8_t tdo;
    uint8_t tms;
    uint8_t tres;
    uint8_t trst;
} ShimHwStatus;

typedef void (*LogFn)(const char *);
typedef void (*ProgressFn)(const char *, const char *, int);

static int g_is_open = 0;
static int g_is_connected = 0;
static int g_is_halted = 0;
static int g_suppress_before_open = 0;
static int g_suppress_rc = 0;
static int g_disable_info_seen = 0;
static int g_enable_flash_dl_rc = 0;
static int g_disable_skip_1_rc = 0;
static int g_disable_skip_0_calls = 0;
static int g_write_mode = 0; /* 0=full, 1=short, 2=zero, 3=neg */
static int g_read_rc = 0;
static int g_halt_rc = 0;
static int g_end_dl_rc = 0;
static int g_begin_dl_calls = 0;
static int g_end_dl_calls = 0;
static int g_close_calls = 0;
static int g_reset_calls = 0;
static int g_flash_cache_calls = 0;
static int g_erase_chip_calls = 0;
static void (*g_on_halt)(void) = NULL;
static void (*g_on_write_mem)(void) = NULL;
static uint8_t g_mem[512 * 1024];

SHIM_EXPORT void Shim_ResetState(void)
{
    g_is_open = 0;
    g_is_connected = 0;
    g_is_halted = 0;
    g_suppress_before_open = 0;
    g_suppress_rc = 0;
    g_disable_info_seen = 0;
    g_enable_flash_dl_rc = 0;
    g_disable_skip_1_rc = 0;
    g_disable_skip_0_calls = 0;
    g_write_mode = 0;
    g_read_rc = 0;
    g_halt_rc = 0;
    g_end_dl_rc = 0;
    g_begin_dl_calls = 0;
    g_end_dl_calls = 0;
    g_close_calls = 0;
    g_reset_calls = 0;
    g_flash_cache_calls = 0;
    g_erase_chip_calls = 0;
    g_on_halt = NULL;
    g_on_write_mem = NULL;
    memset(g_mem, 0xFF, sizeof(g_mem));
}

SHIM_EXPORT void Shim_SetExtraConfig(int halt_rc,
                                     int end_dl_rc,
                                     void (*on_halt)(void),
                                     void (*on_write_mem)(void))
{
    g_halt_rc = halt_rc;
    g_end_dl_rc = end_dl_rc;
    g_on_halt = on_halt;
    g_on_write_mem = on_write_mem;
}

SHIM_EXPORT int Shim_GetEraseChipCalls(void)
{
    return g_erase_chip_calls;
}

SHIM_EXPORT void Shim_SetConfig(int suppress_rc,
                                int enable_flash_dl_rc,
                                int disable_skip_1_rc,
                                int write_mode,
                                int read_rc)
{
    g_suppress_rc = suppress_rc;
    g_enable_flash_dl_rc = enable_flash_dl_rc;
    g_disable_skip_1_rc = disable_skip_1_rc;
    g_write_mode = write_mode;
    g_read_rc = read_rc;
}

SHIM_EXPORT void Shim_GetCounters(int *suppress_before_open,
                                  int *disable_info_seen,
                                  int *disable_skip_0_calls,
                                  int *begin_dl_calls,
                                  int *end_dl_calls,
                                  int *close_calls,
                                  int *reset_calls,
                                  int *flash_cache_calls)
{
    if (suppress_before_open) *suppress_before_open = g_suppress_before_open;
    if (disable_info_seen) *disable_info_seen = g_disable_info_seen;
    if (disable_skip_0_calls) *disable_skip_0_calls = g_disable_skip_0_calls;
    if (begin_dl_calls) *begin_dl_calls = g_begin_dl_calls;
    if (end_dl_calls) *end_dl_calls = g_end_dl_calls;
    if (close_calls) *close_calls = g_close_calls;
    if (reset_calls) *reset_calls = g_reset_calls;
    if (flash_cache_calls) *flash_cache_calls = g_flash_cache_calls;
}

SHIM_EXPORT uint32_t JLINK_GetDLLVersion(void) { return 101200u; }

SHIM_EXPORT int JLINK_EMU_GetList(int host_if, ShimEmuConnectInfo *info, int max_infos)
{
    (void)host_if;
    if (!info || max_infos <= 0) return 0;
    memset(info, 0, sizeof(*info));
    info[0].serialNumber = 150711394u;
    strncpy(info[0].product, "J-Link V9", sizeof(info[0].product) - 1);
    return 1;
}

SHIM_EXPORT int JLINK_EMU_SelectByUSBSN(uint32_t sn) { return sn == 150711394u ? 0 : -1; }

SHIM_EXPORT const char *JLINK_OpenEx(LogFn log_cb, LogFn err_cb)
{
    (void)log_cb;
    (void)err_cb;
    g_is_open = 1;
    return NULL;
}

SHIM_EXPORT void JLINK_Close(void)
{
    g_close_calls++;
    g_is_connected = 0;
    g_is_open = 0;
    g_is_halted = 0;
}

SHIM_EXPORT char JLINK_IsOpen(void) { return (char)g_is_open; }

SHIM_EXPORT int JLINK_ExecCommand(const char *cmd, char *err_buf, int err_buf_size)
{
    if (err_buf && err_buf_size > 0)
        err_buf[0] = '\0';
    if (!cmd)
        return -1;
    if (strstr(cmd, "SuppressGUI") != NULL) {
        if (!g_is_open)
            g_suppress_before_open = 1;
        if (g_suppress_rc < 0 && err_buf && err_buf_size > 1)
            snprintf(err_buf, (size_t)err_buf_size, "suppress rejected");
        return g_suppress_rc;
    }
    if (strstr(cmd, "DisableInfoWinFlashDL") != NULL) {
        g_disable_info_seen = 1;
        return 0;
    }
    if (strcmp(cmd, "EnableFlashDL") == 0) {
        if (g_enable_flash_dl_rc < 0 && err_buf && err_buf_size > 1)
            snprintf(err_buf, (size_t)err_buf_size, "flash dl rejected");
        return g_enable_flash_dl_rc;
    }
    if (strcmp(cmd, "SetDisableSkipBlankDataOnProg = 1") == 0) {
        if (g_disable_skip_1_rc < 0 && err_buf && err_buf_size > 1)
            snprintf(err_buf, (size_t)err_buf_size, "blank skip rejected");
        return g_disable_skip_1_rc;
    }
    if (strcmp(cmd, "SetDisableSkipBlankDataOnProg = 0") == 0) {
        g_disable_skip_0_calls++;
        return 0;
    }
    return 0;
}

SHIM_EXPORT int JLINK_TIF_Select(int tif) { return tif == 1 ? 0 : -1; }
SHIM_EXPORT void JLINK_SetSpeed(uint32_t khz) { (void)khz; }

SHIM_EXPORT int JLINK_Connect(void)
{
    g_is_connected = 1;
    return 0;
}

SHIM_EXPORT char JLINK_IsConnected(void) { return (char)g_is_connected; }

SHIM_EXPORT int JLINK_GetHWStatus(ShimHwStatus *status)
{
    if (!status) return -1;
    memset(status, 0, sizeof(*status));
    status->vTarget = 3290u;
    return 0;
}

SHIM_EXPORT uint32_t JLINK_GetId(void) { return 0x2BA01477u; }

SHIM_EXPORT void JLINK_GetFirmwareString(char *buf, int buf_size)
{
    if (buf && buf_size > 0)
        snprintf(buf, (size_t)buf_size, "Shim J-Link V9");
}

SHIM_EXPORT char JLINK_IsHalted(void) { return (char)g_is_halted; }

SHIM_EXPORT char JLINK_Halt(void)
{
    if (g_on_halt)
        g_on_halt();
    if (g_halt_rc == 0)
        g_is_halted = 1;
    return (char)g_halt_rc;
}

SHIM_EXPORT int JLINK_Reset(void)
{
    g_reset_calls++;
    g_is_halted = 1;
    return 0;
}

SHIM_EXPORT void JLINK_Go(void) { g_is_halted = 0; }

SHIM_EXPORT int JLINK_ReadMem(uint32_t addr, uint32_t count, void *data)
{
    if (g_read_rc != 0)
        return g_read_rc;
    if (addr < 0x08000000u || (uint64_t)(addr - 0x08000000u) + count > sizeof(g_mem))
        return 1;
    memcpy(data, g_mem + (addr - 0x08000000u), count);
    return 0;
}

SHIM_EXPORT void JLINK_BeginDownload(uint32_t flags)
{
    (void)flags;
    g_begin_dl_calls++;
}

SHIM_EXPORT int JLINK_WriteMem(uint32_t addr, uint32_t count, const void *data)
{
    if (g_write_mode == 1)
        return (int)(count > 1 ? count / 2 : 0);
    if (g_write_mode == 2)
        return 0;
    if (g_write_mode == 3)
        return -1;
    if (addr < 0x08000000u || (uint64_t)(addr - 0x08000000u) + count > sizeof(g_mem))
        return -1;
    memcpy(g_mem + (addr - 0x08000000u), data, count);
    if (g_on_write_mem)
        g_on_write_mem();
    return (int)count;
}

SHIM_EXPORT int JLINK_EndDownload(void)
{
    g_end_dl_calls++;
    return g_end_dl_rc;
}

SHIM_EXPORT int JLINK_EraseChip(void)
{
    g_erase_chip_calls++;
    memset(g_mem, 0xFF, sizeof(g_mem));
    return 0;
}

SHIM_EXPORT void JLINK_EnableFlashCache(char on)
{
    (void)on;
    g_flash_cache_calls++;
}

SHIM_EXPORT void JLINK_SetFlashProgProgressCallback(ProgressFn cb) { (void)cb; }
SHIM_EXPORT void JLINK_SetWarnOutHandler(LogFn cb) { (void)cb; }
SHIM_EXPORT void JLINK_SetErrorOutHandler(LogFn cb) { (void)cb; }
