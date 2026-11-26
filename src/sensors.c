/* SaberTemp sensor/system reads (PS3 only).
 *
 * Temperature and fan-policy calls are the exact lv2 syscalls
 * IRISMAN uses (source/controlfan.c in Rich's local IRISMAN tree,
 * read and re-implemented here):
 *   sys_game_get_temperature: lv2 syscall 383, sel 0 = CELL, 1 = RSX,
 *                             result is (value >> 24), whole degrees C.
 *   sys_sm_get_fan_policy:    lv2 syscall 409, id 0; speed is a raw
 *                             0-255 duty byte, converted to percent.
 * IP comes from netCtlGetInfo, the same call Neon Lounge uses.
 * Everything validates before writing outputs: on any failure the
 * caller's value is left untouched and the UI prints "n/a". */
#include "sensors.h"
#include <ppu-lv2.h>
#include <net/net.h>
#include <net/netctl.h>
#include <lv2/sysfs.h>
#include <sys/memory.h>
#include <sysutil/video.h>
#include <stdio.h>
#include <string.h>

/* ---- raw lv2 wrappers (IRISMAN idiom) ---- */
static int sys_game_get_temperature(int sel, uint32_t *temperature) {
    uint32_t temp = 0;
    lv2syscall2(383, (uint64_t)sel, (uint64_t)&temp);
    *temperature = (temp >> 24);
    return_to_user_prog(int);
}

static int sys_sm_get_fan_policy(uint8_t id, uint8_t *st, uint8_t *mode,
                                 uint8_t *speed, uint8_t *unknown) {
    lv2syscall5(409, (uint64_t)id, (uint64_t)st, (uint64_t)mode,
                (uint64_t)speed, (uint64_t)unknown);
    return_to_user_prog(int);
}

static int sys_cobra_get_version(uint32_t *version) {
    lv2syscall2(8, 0x7000ULL, (uint64_t)version);
    return_to_user_prog(int);
}

static int sys_time_get_system_time(uint64_t *usec) {
    lv2syscall1(347, (uint64_t)usec);
    return_to_user_prog(int);
}

/* ---- network stack bring-up ----
 * ORDER IS LOAD-BEARING: netInitialize() must run BEFORE
 * netCtlInit(). The firmware netctl module waits on the network
 * library's services; v1.00 called netCtlInit() alone from main()
 * and the console hard-froze at that call - banner in st.log,
 * black screen, no first frame, webMAN restart required. Neon
 * Lounge's update_net_init() (update.c) uses exactly this order -
 * netInitialize(), then netCtlInit() - and runs on this console.
 * Idempotent: only the first call does anything, and the result
 * (up or failed) is latched for the session. */
static int g_net_state;   /* 0 = not tried, 1 = up, -1 = failed */

int st_net_init(void) {
    if (g_net_state > 0) return 0;
    if (g_net_state < 0) return -1;
    if (netInitialize() != 0) { g_net_state = -1; return -1; }
    if (netCtlInit() != 0) { g_net_state = -1; return -1; }
    g_net_state = 1;
    return 0;
}

/* ---- temperatures ---- */
int st_sensors_temps(int *cpu_c, int *rsx_c) {
    uint32_t c = 0, r = 0;
    if (sys_game_get_temperature(0, &c) != 0) return -1;
    if (sys_game_get_temperature(1, &r) != 0) return -1;
    /* sanity: a real sensor reads between 1 and 130 C; anything else
     * means the reading is not trustworthy on this firmware */
    if (c < 1 || c > 130 || r < 1 || r > 130) return -1;
    if (cpu_c) *cpu_c = (int)c;
    if (rsx_c) *rsx_c = (int)r;
    return 0;
}

/* ---- fan ---- */
int st_sensors_fan(int *speed_pct, const char **policy_out) {
    uint8_t st = 0, mode = 0, speed = 0, unknown = 0;
    if (sys_sm_get_fan_policy(0, &st, &mode, &speed, &unknown) != 0)
        return -1;
    if (speed_pct) *speed_pct = (int)speed * 100 / 255;
    if (policy_out) {
        /* mode 0 is the SM's own automatic control; other modes are
         * set by payloads/webMAN and are reported unnamed rather
         * than guessed at */
        *policy_out = (mode == 0) ? "SYSCON (auto)" : NULL;
    }
    return 0;
}

/* ---- HDD space ----
 * This PSL1GHT build has no statvfs; the SDK's own sys_fs call is
 * sysFsGetFreeSize (lv2/sysfs.h, libsysfs), which reports the block
 * size and free block count only - it has no total-blocks output.
 * So free space is measured for real, and total is reported as 0
 * (unknown): the UI prints free space alone rather than inventing
 * a capacity, and the checklist's space verdict degrades to n/a. */
int st_sensors_hdd(uint64_t *free_b, uint64_t *total_b) {
    uint32_t block_size = 0;
    uint64_t free_blocks = 0;
    if (sysFsGetFreeSize("/dev_hdd0", &block_size, &free_blocks) != 0)
        return -1;
    if (block_size == 0) return -1;
    if (free_b) *free_b = free_blocks * (uint64_t)block_size;
    if (total_b) *total_b = 0;
    return 0;
}

/* ---- firmware ----
 * Base version: parsed from /dev_flash/vsh/etc/version.txt, the
 * version file the firmware itself ships. CFW: Evilnat leaves its
 * xai plugin module in flash; Cobra answers syscall 8 GET_VERSION
 * (opcode 0x7000, per IRISMAN's cobra.h). The Cobra version NUMBER
 * is deliberately not decoded for display - its encoding is not
 * verified here, and this app never prints a value it cannot back. */
static int read_first_line(const char *path, char *buf, int cap) {
    FILE *f = fopen(path, "r");
    int n;
    if (!f) return -1;
    if (fgets(buf, cap, f) == NULL) { fclose(f); return -1; }
    fclose(f);
    n = 0;
    while (buf[n] && buf[n] != '\n' && buf[n] != '\r') n++;
    buf[n] = 0;
    return 0;
}

static int file_exists(const char *path) {
    FILE *f = fopen(path, "r");
    if (f) { fclose(f); return 1; }
    return 0;
}

int st_sensors_firmware(char *ver, int ver_cap, char *cfw, int cfw_cap) {
    char line[128];
    int got = 0;
    if (ver && ver_cap > 0) ver[0] = 0;
    if (cfw && cfw_cap > 0) cfw[0] = 0;
    if (read_first_line("/dev_flash/vsh/etc/version.txt",
                        line, sizeof(line)) == 0) {
        char *p = line;
        while (*p) {
            if ((p[0] >= '0' && p[0] <= '9') && p[1] == '.' &&
                p[2] >= '0' && p[2] <= '9' && p[3] >= '0' && p[3] <= '9') {
                if (ver && ver_cap > 4) {
                    memcpy(ver, p, 4);
                    ver[4] = 0;
                    got = 1;
                }
                break;
            }
            p++;
        }
    }
    if (cfw && cfw_cap > 0) {
        uint32_t cobra_ver = 0;
        int cobra = (sys_cobra_get_version(&cobra_ver) == 0 && cobra_ver != 0);
        int evilnat = file_exists("/dev_flash/vsh/module/xai_plugin.sprx");
        if (evilnat && cobra) snprintf(cfw, cfw_cap, "Evilnat (Cobra)");
        else if (evilnat) snprintf(cfw, cfw_cap, "Evilnat");
        else if (cobra) snprintf(cfw, cfw_cap, "Cobra CFW");
    }
    return got ? 0 : -1;
}

/* ---- uptime (syscall 347: microseconds since boot) ---- */
int st_sensors_uptime(uint64_t *secs) {
    uint64_t us = 0;
    if (sys_time_get_system_time(&us) != 0) return -1;
    if (us == 0) return -1;
    *secs = us / 1000000ULL;
    if (*secs > 86400ULL * 365ULL) return -1;  /* not boot-relative */
    return 0;
}

/* ---- IP (Neon Lounge pattern) ---- */
int st_sensors_ip(char *buf, int cap) {
    union net_ctl_info info;
    if (!buf || cap <= 0) return -1;
    if (st_net_init() != 0) return -1;
    buf[0] = 0;
    memset(&info, 0, sizeof(info));
    if (netCtlGetInfo(NET_CTL_INFO_IP_ADDRESS, &info) != 0) return -1;
    if (!info.ip_address[0]) return -1;
    snprintf(buf, cap, "%s", info.ip_address);
    return 0;
}

/* ---- resolution ---- */
int st_sensors_resolution(char *buf, int cap) {
    videoState state;
    videoResolution res;
    if (!buf || cap <= 0) return -1;
    if (videoGetState(VIDEO_PRIMARY, 0, &state) != 0) return -1;
    if (videoGetResolution(state.displayMode.resolution, &res) != 0) return -1;
    snprintf(buf, cap, "%dx%d", res.width, res.height);
    return 0;
}

/* ---- memory ----
 * sys_memory_get_user_memory_size is lv2 syscall 352 in the IRISMAN/
 * webMAN syscall tables; this PSL1GHT build declares no header type
 * for it, so it is called with the same raw lv2syscall idiom as the
 * temperature/fan reads above, with the documented two-u32 result
 * struct. Results are range-checked before use; anything implausible
 * is reported n/a rather than printed. */
struct st_mem_info { uint32_t total_user_memory; uint32_t available_user_memory; };
static int sys_memory_get_user_memory_size(struct st_mem_info *info) {
    lv2syscall1(352, (uint64_t)info);
    return_to_user_prog(int);
}

int st_sensors_memory(uint64_t *total_b, uint64_t *avail_b) {
    struct st_mem_info info;
    memset(&info, 0, sizeof(info));
    if (sys_memory_get_user_memory_size(&info) != 0) return -1;
    if (info.total_user_memory == 0) return -1;
    if (info.available_user_memory > info.total_user_memory) return -1;
    if (total_b) *total_b = info.total_user_memory;
    if (avail_b) *avail_b = info.available_user_memory;
    return 0;
}
