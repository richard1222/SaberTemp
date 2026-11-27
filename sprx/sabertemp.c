/* sabertemp.sprx - SaberTemp game-session temperature logger.
 *
 * Minimal VSH plugin in the webMAN pattern: one polling thread,
 * raw lv2 syscalls only, no UI, tiny footprint. While loaded it
 * appends one sample every 10 s to /dev_hdd0/tmp/sabertemp_game.log:
 *
 *   STG START <boot_seconds>
 *   STG <boot_seconds> <cpu_c> <rsx_c>
 *   STG END <boot_seconds>
 *
 * Timestamps are seconds since boot (lv2 system time): sessions are
 * delimited by the START/END markers, and SaberTemp's Game Temps
 * screen reports the last session's duration/peaks/averages, so a
 * monotonic boot clock is all that is needed.
 *
 * Temperatures use lv2 syscall 383, the same call IRISMAN and
 * webMAN use (sel 0 = CELL, 1 = RSX, result >> 24).
 *
 * The log is bounded: at startup, if it exceeds ~512 KB the oldest
 * data is dropped by deleting and recreating the file (sessions are
 * also summarized by the app, and a fresh log per plugin enable is
 * acceptable). All failures are silent - a logger must never disturb
 * the game it watches.
 *
 * Build note (v1.01): this PSL1GHT install has no PRX build rules,
 * so the module glue Sony's SDK generates from SYS_MODULE_INFO /
 * SYS_MODULE_START / SYS_MODULE_STOP lives in prx_glue.S instead
 * (module info + the management export entry carrying the start /
 * stop function ids), the file is linked as a shared ELF at base 0
 * with prx.ld, and sprx/make_sprx.py converts it to a real PRX
 * (type 0xFFA4 + SCE PPURELA relocations) before fself wrapping.
 * Thread create/join/sleep use the sysPrxForUser stubs from the
 * SDK's liblv2 (the only imported library); everything else is raw
 * lv2 syscalls, exactly as before.
 */
#include <sys/prx.h>
#include <sys/thread.h>
#include <sys/systime.h>
#include <ppu-lv2.h>
#include <stddef.h>
#include <stdint.h>

#define LOG_PATH "/dev_hdd0/tmp/sabertemp_game.log"
#define LOG_MAX_BYTES (512 * 1024)
#define SAMPLE_SECONDS 10

/* lv2 sys_fs numbers (webMAN-proven) */
#define SYS_FS_OPEN    801
#define SYS_FS_READ    802
#define SYS_FS_WRITE   803
#define SYS_FS_CLOSE   804
#define SYS_FS_UNLINK  810
#define SYS_FS_LSEEK   818

#define FS_O_WRONLY 0x00000001
#define FS_O_APPEND 0x00000008
#define FS_O_CREAT  0x00000100
#define FS_O_TRUNC  0x00000200
#define FS_SEEK_END 2

static volatile int g_stop;
static sys_ppu_thread_t g_thread;
static int g_thread_created;

static int fs_open(const char *path, int flags, int *fd) {
    lv2syscall6(SYS_FS_OPEN, (uint64_t)path, (uint64_t)flags, (uint64_t)fd,
                0, 0, 0);
    return_to_user_prog(int);
}

static int fs_write(int fd, const void *buf, uint64_t size, uint64_t *written) {
    lv2syscall4(SYS_FS_WRITE, (uint64_t)fd, (uint64_t)buf, size,
                (uint64_t)written);
    return_to_user_prog(int);
}

static int fs_close(int fd) {
    lv2syscall1(SYS_FS_CLOSE, (uint64_t)fd);
    return_to_user_prog(int);
}

static int fs_unlink(const char *path) {
    lv2syscall1(SYS_FS_UNLINK, (uint64_t)path);
    return_to_user_prog(int);
}

static int fs_size_end(int fd, uint64_t *pos_out) {
    /* sys_fs_lseek(fd, offset, whence, out_pos): result via pointer */
    lv2syscall4(SYS_FS_LSEEK, (uint64_t)fd, 0, (uint64_t)FS_SEEK_END,
                (uint64_t)pos_out);
    return_to_user_prog(int);
}

static int sys_time_get_system_time(uint64_t *usec) {
    lv2syscall1(347, (uint64_t)usec);
    return_to_user_prog(int);
}

static int get_temperature(int sel, uint32_t *temperature) {
    uint32_t temp = 0;
    lv2syscall2(383, (uint64_t)sel, (uint64_t)&temp);
    *temperature = (temp >> 24);
    return_to_user_prog(int);
}

static int boot_seconds(uint64_t *secs) {
    uint64_t us = 0;
    if (sys_time_get_system_time(&us) != 0) return -1;
    if (us == 0) return -1;
    *secs = us / 1000000ULL;
    return 0;
}

/* tiny local formatter: appends "STG <a> <b> <c>\n" style lines
 * without libc stdio (keeps the plugin dependency-free) */
static int fmt_u64(char *buf, int pos, uint64_t v) {
    char tmp[24];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) buf[pos++] = tmp[--n];
    return pos;
}

static int fmt_line(char *buf, const char *kind, uint64_t ts,
                    int with_temps, uint32_t cpu, uint32_t rsx) {
    int pos = 0;
    const char *p = kind;
    while (*p) buf[pos++] = *p++;
    buf[pos++] = ' ';
    pos = fmt_u64(buf, pos, ts);
    if (with_temps) {
        buf[pos++] = ' ';
        pos = fmt_u64(buf, pos, cpu);
        buf[pos++] = ' ';
        pos = fmt_u64(buf, pos, rsx);
    }
    buf[pos++] = '\n';
    return pos;
}

static void log_line(const char *kind, uint64_t ts, int with_temps,
                     uint32_t cpu, uint32_t rsx) {
    int fd;
    char buf[96];
    int len;
    uint64_t written = 0;
    if (fs_open(LOG_PATH, FS_O_WRONLY | FS_O_CREAT | FS_O_APPEND, &fd) != 0)
        return;
    len = fmt_line(buf, kind, ts, with_temps, cpu, rsx);
    (void)fs_write(fd, buf, (uint64_t)len, &written);
    (void)fs_close(fd);
}

static void logger_thread(void *arg) {
    uint64_t ts = 0;
    (void)arg;
    /* bound the log: if it is already large at startup, start fresh */
    {
        int fd;
        if (fs_open(LOG_PATH, FS_O_WRONLY, &fd) == 0) {
            uint64_t pos = 0;
            int rc = fs_size_end(fd, &pos);
            (void)fs_close(fd);
            if (rc == 0 && pos > LOG_MAX_BYTES) (void)fs_unlink(LOG_PATH);
        }
    }
    if (boot_seconds(&ts) == 0)
        log_line("STG START", ts, 0, 0, 0);
    while (!g_stop) {
        uint32_t cpu = 0, rsx = 0;
        int okc, okr;
        okc = (get_temperature(0, &cpu) == 0 && cpu >= 1 && cpu <= 130);
        okr = (get_temperature(1, &rsx) == 0 && rsx >= 1 && rsx <= 130);
        if (okc && okr && boot_seconds(&ts) == 0)
            log_line("STG", ts, 1, cpu, rsx);
        /* sleep in 1 s slices so module stop stays responsive */
        {
            int i;
            for (i = 0; i < SAMPLE_SECONDS && !g_stop; i++)
                sysSleep(1);
        }
    }
    if (boot_seconds(&ts) == 0)
        log_line("STG END", ts, 0, 0, 0);
    /* returning exits the thread (sysThreadCreate wrapper) */
}

int sabertemp_start(size_t args, const void *argp) {
    (void)args;
    (void)argp;
    g_stop = 0;
    g_thread_created =
        (sysThreadCreate(&g_thread, logger_thread, NULL, 1001,
                         0x4000, THREAD_JOINABLE,
                         (char *)"sabertemp_logger") == 0);
    return SYS_PRX_RESIDENT;
}

int sabertemp_stop(size_t args, const void *argp) {
    uint64_t ret = 0;
    (void)args;
    (void)argp;
    g_stop = 1;
    if (g_thread_created) {
        sysThreadJoin(g_thread, &ret);
        g_thread_created = 0;
    }
    return SYS_PRX_STOP_OK;
}
