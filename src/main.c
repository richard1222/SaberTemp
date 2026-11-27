/* SaberTemp - overclock stability tester + console health dashboard
 * by Richard (Saber).
 *
 * Screens: Dashboard / Stress Tests (CPU / RSX / Combined) /
 * Game Temps (companion SPRX log) / HDD Check / System Check.
 *
 * The app is read-only outside its own USRDIR with ONE sanctioned
 * exception: the Game Temps screen installs the companion logger
 * plugin - it copies sabertemp.sprx into /dev_hdd0/plugins and
 * adds/removes its line in /dev_hdd0/boot_plugins.txt. That edit
 * follows the SaberPlugins discipline: the current file is backed
 * up to USRDIR/backups and readback-verified first, the new text
 * is staged in a temp file and verified there, then written to the
 * destination directly, read back and byte-compared, and restored
 * from the backup on any mismatch.
 *
 * v1.01 wrote the destination via temp file + rename() and the
 * edit FAILED on Rich's console: lv2's rename will not replace an
 * existing file. The console evidence was unambiguous - the
 * backup copy, whose destination did not exist yet, went through
 * the identical code and succeeded, the SPRX copy (a direct
 * write) succeeded, the live boot_plugins.txt kept its old bytes
 * and mtime, and the /dev_hdd0 directory mtime showed the temp
 * file had been created and removed around it. v1.02's writer
 * (st_write_verified in vitals.c) never renames over the target,
 * and logs the exact failing step + errno so any future failure
 * is self-diagnosing.
 *
 * Rendering: Neon Lounge's display stack (native RSX flip of a
 * 1280x720 SDL canvas) and its ui.c primitives, reused unchanged.
 * Startup follows the Controller Tester pattern exactly: SDL_Init
 * first, plain-stdio log after - that ordering is proven on Rich's
 * console; do not "fix" it.
 *
 * ONE deliberate deviation, learned the hard way: v1.00 called
 * netCtlInit() bare at startup and HARD-FROZE the console (banner
 * in st.log, then nothing - black screen, webMAN restart needed).
 * The firmware netctl module waits on the network library, so
 * netInitialize() must run first; Neon Lounge's update_net_init()
 * uses exactly that order on this console. Net bring-up now lives
 * in sensors.c (st_net_init) and every startup step leaves a raw
 * boot checkpoint in st.log (st_boot), so any future startup hang
 * names the exact call that never returned.
 */
#include <SDL.h>
#include <io/pad.h>
#include <sysutil/sysutil.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "display.h"
#include "ui.h"
#include "runtime_ps3.h"
#include "version.h"
#include "vitals.h"
#include "sensors.h"
#include "stress.h"
#include "hddtest.h"

#define ASSETS "/dev_hdd0/game/STMP00001/USRDIR/"
#define OC_PATH "/dev_hdd0/overclock.txt"
#define GAME_LOG_PATH "/dev_hdd0/tmp/sabertemp_game.log"
#define SPRX_DEST "/dev_hdd0/plugins/sabertemp.sprx"
#define BOOT_PLUGINS_PATH "/dev_hdd0/boot_plugins.txt"
#define BOOT_BACKUP_DIR   ASSETS "backups"
#define BOOT_BACKUP_PATH  ASSETS "backups/boot_plugins.txt"
#define SPRX_LINE         "/dev_hdd0/plugins/sabertemp.sprx"
#define HDD_TMP ASSETS "hddtest.tmp"
#define HDD_TEST_BYTES (128ull * 1024ull * 1024ull)

#define COL_BG        0x0a0c10
#define COL_PANEL     0x171c26
#define COL_PANEL2    0x11151c
#define COL_EDGE      0x2e3646
#define COL_TEXT      0xe9eef5
#define COL_DIM       0x8b96a5
#define COL_FAINT     0x565f6d
#define COL_ACCENT    0x58a6ff
#define COL_ON_ACCENT 0x0a0c10
#define COL_GOOD      0x3fb96f
#define COL_WARN      0xffb84d
#define COL_BAD       0xe5534b

/* button bits (local numbering) */
#define B_UP     (1u << 0)
#define B_DOWN   (1u << 1)
#define B_LEFT   (1u << 2)
#define B_RIGHT  (1u << 3)
#define B_CROSS  (1u << 4)
#define B_CIRCLE (1u << 5)
#define B_TRI    (1u << 6)
#define B_SQUARE (1u << 7)
#define B_START  (1u << 8)
#define B_SELECT (1u << 9)
#define B_L1     (1u << 10)
#define B_R1     (1u << 11)

typedef enum {
    SCR_DASH, SCR_STRESS_MENU, SCR_STRESS_RUN, SCR_STRESS_RESULT,
    SCR_GAME, SCR_HDD, SCR_SYSCHECK
} Screen;

static FILE *g_log;
static void st_logf(const char *fmt, ...) {
    char line[512];
    va_list ap;
    if (!g_log) return;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    fputs(line, g_log);
    fputc('\n', g_log);
    fflush(g_log);
}

/* Raw-stdio boot checkpoint: open/write/fflush/close per line,
 * independent of g_log, so the last line in st.log always names the
 * startup step that was REACHED even if the very next call hangs
 * the process (the pattern that cracked the SaberFetch freeze). */
static void st_boot(const char *msg) {
    FILE *f = fopen(ASSETS "st.log", "a");
    if (!f) return;
    fputs(msg, f);
    fputc('\n', f);
    fflush(f);
    fclose(f);
}

/* ---------------- shared state ---------------- */
static Screen g_screen = SCR_DASH;
static Uint32 g_prev_mask;
static Uint32 g_exit_hold_since;

/* dashboard readings: -1 / empty = not read yet or unreadable */
static int g_cpu = -1, g_rsx = -1, g_fan = -1;
static const char *g_fan_policy;
static uint64_t g_hdd_free, g_hdd_total;
static int g_hdd_ok;
static char g_fw_ver[8], g_fw_cfw[48];
static int g_fw_ok;
static uint64_t g_uptime;
static int g_uptime_ok;
static char g_ip[32];
static int g_ip_ok;
static char g_res[24];
static int g_res_ok;
static uint64_t g_mem_total, g_mem_avail;
static int g_mem_ok;
static StOcInfo g_oc;

/* stress session */
static StStressMode g_test_mode = ST_MODE_COMBINED;
static int g_duration_idx = 1;                 /* 5/10/15/30 -> idx 1 = 10 */
static const uint32_t g_durations[4] = { 300, 600, 900, 1800 };
static StStressTrack g_track;
static StVerdict g_verdict = ST_VERDICT_NONE;
static uint32_t g_run_start;                   /* SDL ticks, seconds base */
static uint32_t g_run_elapsed;
static int g_hist_cpu[120], g_hist_rsx[120], g_hist_n;

/* game temps */
static StGameSession g_game;
static int g_game_loaded;
static int g_boot_enabled;
static char g_game_msg[128];

/* hdd check */
static StHddTest *g_hdd_test;
static StHddPhase g_hdd_phase;
static uint32_t g_hdd_write_x100, g_hdd_read_x100;
static int g_hdd_have_write, g_hdd_have_read, g_hdd_error;
static char g_hdd_msg[128];

/* ---------------- helpers ---------------- */
static char *read_file_capped(const char *path, size_t cap) {
    FILE *f = fopen(path, "rb");
    char *buf;
    size_t n;
    if (!f) return NULL;
    buf = (char *)malloc(cap + 1);
    if (!buf) { fclose(f); return NULL; }
    n = fread(buf, 1, cap, f);
    fclose(f);
    buf[n] = 0;
    return buf;
}

static void refresh_oc(void) {
    char *txt = read_file_capped(OC_PATH, 4096);
    if (!txt) {
        g_oc.present = 0;
        g_oc.parsed = 0;
        g_oc.core_mhz = g_oc.mem_mhz = 0;
        return;
    }
    (void)st_oc_parse(txt, &g_oc);
    free(txt);
}

static void refresh_slow(void) {
    /* the once-a-second dashboard refresh. On the FIRST call only,
     * each sensor step leaves a boot checkpoint, so a hang in any
     * single read names itself in st.log. */
    static int first = 1;
    int c = -1, r = -1;
    if (first) st_boot("boot: refresh begin");
    if (st_sensors_temps(&c, &r) == 0) { g_cpu = c; g_rsx = r; }
    else { g_cpu = -1; g_rsx = -1; }
    if (first) st_boot("boot: refresh temps ok");
    g_fan = -1;
    g_fan_policy = NULL;
    (void)st_sensors_fan(&g_fan, &g_fan_policy);
    if (first) st_boot("boot: refresh fan ok");
    g_hdd_ok = (st_sensors_hdd(&g_hdd_free, &g_hdd_total) == 0);
    if (first) st_boot("boot: refresh hdd ok");
    g_fw_ok = (st_sensors_firmware(g_fw_ver, sizeof(g_fw_ver),
                                   g_fw_cfw, sizeof(g_fw_cfw)) == 0);
    if (first) st_boot("boot: refresh firmware ok");
    g_uptime_ok = (st_sensors_uptime(&g_uptime) == 0);
    if (first) st_boot("boot: refresh uptime ok");
    g_ip_ok = (st_sensors_ip(g_ip, sizeof(g_ip)) == 0);
    if (first) st_boot("boot: refresh ip ok");
    g_res_ok = (st_sensors_resolution(g_res, sizeof(g_res)) == 0);
    if (first) st_boot("boot: refresh res ok");
    g_mem_ok = (st_sensors_memory(&g_mem_total, &g_mem_avail) == 0);
    if (first) st_boot("boot: refresh mem ok");
    refresh_oc();
    if (first) { st_boot("boot: refresh oc ok"); first = 0; }
}

static Uint32 temp_color(int c) {
    if (c < 0) return COL_DIM;
    if (c >= ST_TEMP_WARN_C) return COL_BAD;
    if (c >= 70) return COL_WARN;
    return COL_GOOD;
}

static void fmt_temp(char *buf, size_t cap, int c) {
    if (c < 0) snprintf(buf, cap, "n/a");
    else snprintf(buf, cap, "%d C (%d F)", c, st_temp_f(c));
}

/* ---------------- pad ---------------- */
/* ioPadGetData zero-fills and reports len == 0 when nothing changed
 * (the Controller Tester lesson): a per-port cached mask keeps held
 * buttons held instead of flickering them off every other frame. */
static Uint32 g_port_mask[4];
static Uint32 read_pad_mask(void) {
    Uint32 m = 0;
    int p;
    for (p = 0; p < 4; p++) {
        padData d;
        Uint32 pm = 0;
        memset(&d, 0, sizeof(d));
        if (ioPadGetData((u32)p, &d) == 0 && d.len > 0) {
            if (d.BTN_UP) pm |= B_UP;
            if (d.BTN_DOWN) pm |= B_DOWN;
            if (d.BTN_LEFT) pm |= B_LEFT;
            if (d.BTN_RIGHT) pm |= B_RIGHT;
            if (d.BTN_CROSS) pm |= B_CROSS;
            if (d.BTN_CIRCLE) pm |= B_CIRCLE;
            if (d.BTN_TRIANGLE) pm |= B_TRI;
            if (d.BTN_SQUARE) pm |= B_SQUARE;
            if (d.BTN_START) pm |= B_START;
            if (d.BTN_SELECT) pm |= B_SELECT;
            if (d.BTN_L1) pm |= B_L1;
            if (d.BTN_R1) pm |= B_R1;
            g_port_mask[p] = pm;
        }
        m |= g_port_mask[p];
    }
    return m;
}

static int exit_gesture(Uint32 mask, Uint32 now) {
    if ((mask & (B_START | B_SELECT)) == (B_START | B_SELECT)) {
        if (!g_exit_hold_since) g_exit_hold_since = now;
        return now - g_exit_hold_since >= 1500;
    }
    g_exit_hold_since = 0;
    return 0;
}

/* ---------------- drawing basics ---------------- */
static void draw_header(SDL_Surface *s, const char *title) {
    char line[96];
    ui_rect(s, 0, 0, 1280, 720, COL_BG);
    ui_text(s, 36, 22, 42, COL_TEXT, title);
    snprintf(line, sizeof(line), "by %s - v%s", ST_AUTHOR, ST_VERSION);
    ui_text(s, 38, 72, 18, COL_DIM, line);
    ui_rect(s, 36, 104, 1208, 2, COL_EDGE);
}

static void draw_oc_line(SDL_Surface *s, int x, int y) {
    char line[128];
    if (g_oc.present && g_oc.parsed)
        snprintf(line, sizeof(line), "OVERCLOCK: %d / %d MHz (core / mem)",
                 g_oc.core_mhz, g_oc.mem_mhz);
    else if (g_oc.present)
        snprintf(line, sizeof(line), "OVERCLOCK: file present, values unreadable");
    else
        snprintf(line, sizeof(line), "OVERCLOCK: none (stock clocks)");
    ui_text(s, x, y, 18, COL_WARN, line);
}

static void panel(SDL_Surface *s, int x, int y, int w, int h) {
    ui_rect(s, x, y, w, h, COL_PANEL);
    ui_rect(s, x, y, w, 2, COL_EDGE);
    ui_rect(s, x, y + h - 2, w, 2, COL_EDGE);
    ui_rect(s, x, y, 2, h, COL_EDGE);
    ui_rect(s, x + w - 2, y, 2, h, COL_EDGE);
}

/* ---------------- dashboard ---------------- */
static int g_menu_sel;   /* 0 stress, 1 game, 2 hdd, 3 syscheck */
static const char *g_menu_items[4] = {
    "STRESS TESTS", "GAME TEMPS", "HDD CHECK", "SYSTEM CHECK"
};

static void draw_dash(SDL_Surface *s) {
    char line[192], v[96];
    int y = 128, i;
    draw_header(s, "SABERTEMP");
    draw_oc_line(s, 900, 30);

    fmt_temp(v, sizeof(v), g_cpu);
    snprintf(line, sizeof(line), "CPU TEMP      %s", v);
    ui_text(s, 48, y, 26, temp_color(g_cpu), line); y += 40;
    fmt_temp(v, sizeof(v), g_rsx);
    snprintf(line, sizeof(line), "RSX TEMP      %s", v);
    ui_text(s, 48, y, 26, temp_color(g_rsx), line); y += 40;

    if (g_fan >= 0) {
        if (g_fan_policy)
            snprintf(line, sizeof(line), "FAN           %d%% - %s", g_fan, g_fan_policy);
        else
            snprintf(line, sizeof(line), "FAN           %d%%", g_fan);
    } else snprintf(line, sizeof(line), "FAN           n/a");
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;

    if (g_hdd_ok) {
        char fb[32], tb[32];
        st_fmt_bytes(g_hdd_free, fb, sizeof(fb));
        st_fmt_bytes(g_hdd_total, tb, sizeof(tb));
        if (g_hdd_total > 0)
            snprintf(line, sizeof(line), "HDD           %s free of %s", fb, tb);
        else
            snprintf(line, sizeof(line), "HDD           %s free", fb);
    } else snprintf(line, sizeof(line), "HDD           n/a");
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;

    if (g_fw_ok || g_fw_cfw[0])
        snprintf(line, sizeof(line), "FIRMWARE      %s%s%s",
                 g_fw_ok ? g_fw_ver : "n/a",
                 g_fw_cfw[0] ? " - " : "", g_fw_cfw);
    else snprintf(line, sizeof(line), "FIRMWARE      n/a");
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;

    if (g_uptime_ok) {
        st_fmt_uptime(g_uptime, v, sizeof(v));
        snprintf(line, sizeof(line), "UPTIME        %s", v);
    } else snprintf(line, sizeof(line), "UPTIME        n/a");
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;

    snprintf(line, sizeof(line), "IP            %s", g_ip_ok ? g_ip : "n/a");
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;

    snprintf(line, sizeof(line), "RESOLUTION    %s", g_res_ok ? g_res : "n/a");
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;

    if (g_mem_ok) {
        char fb[32], tb[32];
        st_fmt_bytes(g_mem_avail, fb, sizeof(fb));
        st_fmt_bytes(g_mem_total, tb, sizeof(tb));
        snprintf(line, sizeof(line), "MEMORY        %s free of %s", fb, tb);
    } else snprintf(line, sizeof(line), "MEMORY        n/a");
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 48;

    /* menu */
    for (i = 0; i < 4; i++) {
        int x = 48 + i * 300;
        if (i == g_menu_sel) {
            ui_rect(s, x, 560, 280, 52, COL_ACCENT);
            ui_text(s, x + 24, 572, 26, COL_ON_ACCENT, g_menu_items[i]);
        } else {
            panel(s, x, 560, 280, 52);
            ui_text(s, x + 24, 572, 26, COL_TEXT, g_menu_items[i]);
        }
    }
    ui_text(s, 48, 640, 18, COL_DIM,
            "LEFT/RIGHT choose - X open - hold START+SELECT to exit");
    ui_text(s, 48, 668, 18, COL_FAINT,
            "Dashboard refreshes every second. SaberTemp never writes outside its own folder.");
}

/* ---------------- stress ---------------- */
static void stress_begin(void) {
    st_stress_init(&g_track);
    g_verdict = ST_VERDICT_NONE;
    g_hist_n = 0;
    g_run_elapsed = 0;
    if (st_stress_start(g_test_mode) != 0) {
        st_logf("stress start FAILED mode=%s", st_mode_name(g_test_mode));
        g_verdict = ST_VERDICT_ABORT_SENSOR;
        g_screen = SCR_STRESS_RESULT;
        return;
    }
    g_run_start = SDL_GetTicks() / 1000;
    st_logf("RUN START mode=%s duration=%us oc=%s core=%d mem=%d",
            st_mode_name(g_test_mode),
            (unsigned)g_durations[g_duration_idx],
            g_oc.parsed ? "yes" : "no", g_oc.core_mhz, g_oc.mem_mhz);
    g_screen = SCR_STRESS_RUN;
}

static void stress_finish(StVerdict v) {
    g_verdict = v;
    st_stress_stop();
    st_logf("RUN END mode=%s verdict=%s elapsed=%us samples=%d "
            "peak_cpu=%d peak_rsx=%d peak_fan=%d warn=%d iters=%llu",
            st_mode_name(g_test_mode), st_verdict_name(v),
            (unsigned)g_run_elapsed, g_track.samples,
            g_track.peak_cpu, g_track.peak_rsx, g_track.peak_fan,
            g_track.warn, st_stress_iterations());
    g_screen = SCR_STRESS_RESULT;
}

/* one 1 Hz sample tick while a run is active */
static void stress_sample(void) {
    int c = -1, r = -1, fan = -1;
    int ok = (st_sensors_temps(&c, &r) == 0);
    const char *pol = NULL;
    StFeedResult fr;
    (void)st_sensors_fan(&fan, &pol);
    g_cpu = ok ? c : -1;
    g_rsx = ok ? r : -1;
    g_fan = fan;
    fr = st_stress_feed(&g_track, ok, c, ok, r, fan);
    if (ok) {
        if (g_hist_n < 120) {
            g_hist_cpu[g_hist_n] = c;
            g_hist_rsx[g_hist_n] = r;
            g_hist_n++;
        } else {
            memmove(g_hist_cpu, g_hist_cpu + 1, sizeof(int) * 119);
            memmove(g_hist_rsx, g_hist_rsx + 1, sizeof(int) * 119);
            g_hist_cpu[119] = c;
            g_hist_rsx[119] = r;
        }
        st_logf("RUN t=%u cpu=%d rsx=%d fan=%d",
                (unsigned)g_run_elapsed, c, r, fan);
    } else {
        st_logf("RUN t=%u SENSOR FAIL streak=%d",
                (unsigned)g_run_elapsed, g_track.fail_streak);
    }
    if (fr == ST_FEED_ABORT_TEMP) { stress_finish(ST_VERDICT_ABORT_TEMP); return; }
    if (fr == ST_FEED_ABORT_SENSOR) { stress_finish(ST_VERDICT_ABORT_SENSOR); return; }
    if (st_time_done(g_run_start, SDL_GetTicks() / 1000,
                     g_durations[g_duration_idx]))
        stress_finish(ST_VERDICT_COMPLETED);
}

static void draw_graph(SDL_Surface *s, int x, int y, int w, int h) {
    int i;
    panel(s, x, y, w, h);
    ui_text(s, x + 12, y + 8, 18, COL_DIM, "LAST 120 s - CPU blue / RSX amber - 30..100 C");
    if (g_hist_n < 2) return;
    for (i = 1; i < g_hist_n; i++) {
        int x0 = x + 12 + (i - 1) * (w - 24) / 119;
        int x1 = x + 12 + i * (w - 24) / 119;
        int c0 = g_hist_cpu[i - 1], c1 = g_hist_cpu[i];
        int r0 = g_hist_rsx[i - 1], r1 = g_hist_rsx[i];
        int y0, y1;
        if (c0 > 100) c0 = 100;
        if (c1 > 100) c1 = 100;
        if (r0 > 100) r0 = 100;
        if (r1 > 100) r1 = 100;
        y0 = y + h - 10 - (c0 - 30) * (h - 44) / 70;
        y1 = y + h - 10 - (c1 - 30) * (h - 44) / 70;
        ui_line(s, x0, y0, x1, y1, COL_ACCENT);
        y0 = y + h - 10 - (r0 - 30) * (h - 44) / 70;
        y1 = y + h - 10 - (r1 - 30) * (h - 44) / 70;
        ui_line(s, x0, y0, x1, y1, COL_WARN);
    }
    /* abort line at 85 */
    {
        int ay = y + h - 10 - (ST_TEMP_ABORT_C - 30) * (h - 44) / 70;
        ui_line(s, x + 12, ay, x + w - 12, ay, COL_BAD);
    }
}

static void draw_stress_menu(SDL_Surface *s) {
    char line[160], v[64];
    int i, y = 150;
    draw_header(s, "STRESS TESTS");
    draw_oc_line(s, 48, 116);
    ui_text(s, 48, y, 26, COL_TEXT, "TEST"); y += 44;
    for (i = 0; i < 3; i++) {
        const char *names[3] = { "CPU TEST", "RSX / GPU TEST", "COMBINED TEST" };
        if ((StStressMode)i == g_test_mode) {
            ui_rect(s, 64, y - 4, 420, 40, COL_ACCENT);
            ui_text(s, 80, y, 26, COL_ON_ACCENT, names[i]);
        } else {
            ui_text(s, 80, y, 26, COL_DIM, names[i]);
        }
        y += 44;
    }
    y += 12;
    st_fmt_hms(g_durations[g_duration_idx], v, sizeof(v));
    snprintf(line, sizeof(line), "DURATION      < %s >", v);
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 44;
    fmt_temp(v, sizeof(v), g_cpu);
    snprintf(line, sizeof(line), "NOW           CPU %s", v);
    ui_text(s, 48, y, 26, COL_DIM, line); y += 32;
    fmt_temp(v, sizeof(v), g_rsx);
    snprintf(line, sizeof(line), "              RSX %s", v);
    ui_text(s, 48, y, 26, COL_DIM, line); y += 52;
    snprintf(line, sizeof(line), "Warns at %d C - auto-stops at %d C - sensors sampled every second",
             ST_TEMP_WARN_C, ST_TEMP_ABORT_C);
    ui_text(s, 48, y, 18, COL_WARN, line); y += 30;
    ui_text(s, 48, y, 18, COL_DIM,
            "UP/DOWN test - LEFT/RIGHT duration - X start - CIRCLE back");
}

static void draw_stress_run(SDL_Surface *s) {
    char line[192], v[64], e[32], r[32];
    uint32_t dur = g_durations[g_duration_idx];
    if (g_test_mode != ST_MODE_CPU)
        st_stress_gpu_frame(s);
    else
        ui_rect(s, 0, 0, 1280, 720, COL_BG);
    /* HUD panel */
    ui_rect(s, 24, 16, 1232, 300, COL_PANEL2);
    ui_rect(s, 24, 16, 1232, 2, COL_EDGE);
    ui_rect(s, 24, 314, 1232, 2, COL_EDGE);
    snprintf(line, sizeof(line), "STRESS TEST - %s", st_mode_name(g_test_mode));
    ui_text(s, 48, 28, 42, COL_TEXT, line);
    draw_oc_line(s, 700, 36);
    fmt_temp(v, sizeof(v), g_cpu);
    if (g_track.peak_cpu >= 0)
        snprintf(line, sizeof(line), "CPU  %s   peak %d C", v, g_track.peak_cpu);
    else
        snprintf(line, sizeof(line), "CPU  %s   peak --", v);
    ui_text(s, 48, 92, 42, temp_color(g_cpu), line);
    fmt_temp(v, sizeof(v), g_rsx);
    if (g_track.peak_rsx >= 0)
        snprintf(line, sizeof(line), "RSX  %s   peak %d C", v, g_track.peak_rsx);
    else
        snprintf(line, sizeof(line), "RSX  %s   peak --", v);
    ui_text(s, 48, 148, 42, temp_color(g_rsx), line);
    st_fmt_hms(g_run_elapsed, e, sizeof(e));
    st_fmt_hms(dur - (g_run_elapsed < dur ? g_run_elapsed : dur), r, sizeof(r));
    if (g_fan >= 0) snprintf(v, sizeof(v), "%d%%", g_fan);
    else snprintf(v, sizeof(v), "n/a");
    snprintf(line, sizeof(line), "ELAPSED %s   REMAINING %s   FAN %s", e, r, v);
    ui_text(s, 48, 210, 26, COL_TEXT, line);
    /* progress */
    ui_rect(s, 48, 252, 1184, 18, COL_PANEL);
    if (dur) ui_rect(s, 48, 252, (int)(1184ull * g_run_elapsed / dur), 18, COL_ACCENT);
    if (g_track.warn)
        ui_text(s, 48, 278, 26, COL_BAD, "WARNING: TEMPERATURE NEAR LIMIT");
    draw_graph(s, 24, 330, 1232, 300);
    ui_text(s, 48, 652, 18, COL_DIM, "CIRCLE stops the test and returns to the dashboard");
}

static void draw_stress_result(SDL_Surface *s) {
    char line[192], v[64];
    int y = 170;
    draw_header(s, "TEST RESULT");
    {
        Uint32 col = COL_GOOD;
        if (g_verdict == ST_VERDICT_ABORT_TEMP ||
            g_verdict == ST_VERDICT_ABORT_SENSOR) col = COL_BAD;
        else if (g_verdict == ST_VERDICT_USER) col = COL_WARN;
        ui_text(s, 48, 116, 42, col, st_verdict_name(g_verdict));
    }
    snprintf(line, sizeof(line), "TEST          %s", st_mode_name(g_test_mode));
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;
    {
        char e[32], d[32];
        st_fmt_hms(g_run_elapsed, e, sizeof(e));
        st_fmt_hms(g_durations[g_duration_idx], d, sizeof(d));
        snprintf(line, sizeof(line), "DURATION RUN  %s of %s", e, d);
    }
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;
    if (g_track.peak_cpu >= 0)
        snprintf(v, sizeof(v), "%d C (%d F)", g_track.peak_cpu,
                 st_temp_f(g_track.peak_cpu));
    else snprintf(v, sizeof(v), "n/a");
    snprintf(line, sizeof(line), "PEAK CPU      %s", v);
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;
    if (g_track.peak_rsx >= 0)
        snprintf(v, sizeof(v), "%d C (%d F)", g_track.peak_rsx,
                 st_temp_f(g_track.peak_rsx));
    else snprintf(v, sizeof(v), "n/a");
    snprintf(line, sizeof(line), "PEAK RSX      %s", v);
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;
    if (g_track.peak_fan >= 0) snprintf(v, sizeof(v), "%d%%", g_track.peak_fan);
    else snprintf(v, sizeof(v), "n/a");
    snprintf(line, sizeof(line), "PEAK FAN      %s", v);
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;
    snprintf(line, sizeof(line), "WARN (%d C) REACHED  %s",
             ST_TEMP_WARN_C, g_track.warn ? "YES" : "no");
    ui_text(s, 48, y, 26, g_track.warn ? COL_WARN : COL_TEXT, line); y += 52;
    draw_oc_line(s, 48, y); y += 40;
    ui_text(s, 48, y, 18, COL_DIM,
            "Full run is in the SaberTemp log - X or CIRCLE back to dashboard");
}

/* ---------------- game temps ---------------- */
static int file_exists2(const char *path) {
    FILE *f = fopen(path, "r");
    if (f) { fclose(f); return 1; }
    return 0;
}

static void game_reload(void) {
    char *txt = read_file_capped(GAME_LOG_PATH, 1024 * 1024);
    char *bp;
    g_game_loaded = 1;
    if (!txt) {
        memset(&g_game, 0, sizeof(g_game));
        g_game.peak_cpu = -1;
        g_game.peak_rsx = -1;
    } else {
        st_game_parse(txt, &g_game);
        free(txt);
    }
    /* probe the boot entry state for the status line */
    bp = read_file_capped(BOOT_PLUGINS_PATH, 64 * 1024);
    g_boot_enabled = (bp && st_bootcfg_has_line(bp, SPRX_LINE)) ? 1 : 0;
    free(bp);
}

/* Read a whole small file with its exact byte length (binary-safe). */
static char *read_exact(const char *path, long *len_out) {
    FILE *f = fopen(path, "rb");
    long len;
    char *buf;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    len = ftell(f);
    if (len <= 0 || len > 4 * 1024 * 1024) { fclose(f); return NULL; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    buf = (char *)malloc((size_t)len);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)len, f) != (size_t)len) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *len_out = len;
    return buf;
}

/* ---------------- plugin install / remove ----------------
 * The Game Temps screen manages the companion logger end to end:
 * the SPRX file copy (verified byte-for-byte) and its line in
 * /dev_hdd0/boot_plugins.txt. The boot file edit is the risky part
 * - a corrupt boot_plugins.txt can break plugin loading - so it
 * uses the SaberPlugins discipline: verified backup first, the new
 * bytes staged + verified in a temp file, the destination written
 * directly (never rename()d over - lv2 rename refuses to replace
 * an existing file; that was the v1.01 failure), readback
 * byte-compare, and restore from the backup on any mismatch. The
 * pure text edits and the writer live in vitals.c (st_bootcfg_*,
 * st_write_verified) and are host-tested. */

/* Length of a file, or -1 when it cannot be read. */
static long file_len(const char *path) {
    FILE *f = fopen(path, "rb");
    long len;
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    len = ftell(f);
    fclose(f);
    return len;
}

/* Detail of the most recent write_verified failure ("step write,
 * errno 5 (Input/output error)"), composed for st.log and the
 * on-screen message so a failed install says exactly what broke. */
static char g_wv_detail[64] = "";

/* Write data to path and verify by readback byte-compare.
 * 0 = the file on disk now holds exactly data[0..len).
 * Thin wrapper over st_write_verified (vitals.c): the writer
 * stages + verifies the bytes in a sibling temp file, then writes
 * the destination DIRECTLY - v1.01's rename()-over-the-target
 * failed on lv2 whenever the file already existed. Every failure
 * is logged here with its step and errno. */
static int write_verified(const char *path, const char *data, size_t len) {
    int err = 0;
    int rc = st_write_verified(path, data, len, &err);
    if (rc == 0) {
        g_wv_detail[0] = 0;
        return 0;
    }
    snprintf(g_wv_detail, sizeof(g_wv_detail), "step %s, errno %d (%s)",
             st_wv_step_name(rc), err,
             err ? strerror(err) : "verify mismatch");
    st_logf("write_verified %s FAILED: %s", path, g_wv_detail);
    return -1;
}

/* Read a whole file as NUL-terminated text with its exact length.
 * NULL on any failure (a missing file included). */
static char *read_text_exact(const char *path, long *len_out) {
    long len = 0;
    char *raw = read_exact(path, &len);
    char *txt;
    if (!raw) return NULL;
    txt = (char *)malloc((size_t)len + 1);
    if (!txt) { free(raw); return NULL; }
    memcpy(txt, raw, (size_t)len);
    txt[len] = 0;
    free(raw);
    if (len_out) *len_out = len;
    return txt;
}

/* Back up the current boot_plugins.txt into USRDIR/backups and
 * verify the copy byte-for-byte. 0 = a verified backup is on disk. */
static int boot_backup(const char *cur, long cur_len) {
    mkdir(BOOT_BACKUP_DIR, 0777);
    return write_verified(BOOT_BACKUP_PATH, cur, (size_t)cur_len);
}

/* Add the logger's line to boot_plugins.txt (backup first, verified
 * write, restore on failure) and compose the result message. */
static void boot_enable(void) {
    long cur_len = 0;
    char *cur = read_text_exact(BOOT_PLUGINS_PATH, &cur_len);
    int existed = (cur != NULL);
    char *newtxt;
    size_t cap;
    int r;
    if (!cur && file_len(BOOT_PLUGINS_PATH) >= 0) {
        /* The file exists but cannot be read whole (or holds an
         * embedded NUL): never clobber a boot file we cannot see. */
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "plugin file installed, but boot_plugins.txt could not be read - not enabling");
        st_logf("sprx install: boot_plugins.txt unreadable, not touched");
        return;
    }
    if (cur && (long)strlen(cur) != cur_len) {
        free(cur);
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "plugin file installed, but boot_plugins.txt looks corrupt - not enabling");
        st_logf("sprx install: boot_plugins.txt has embedded NUL, not touched");
        return;
    }
    if (!cur) {
        /* No boot_plugins.txt yet: start from the format Rich's
         * console uses - a leading blank CRLF line, then paths. */
        cur = (char *)malloc(3);
        if (!cur) {
            snprintf(g_game_msg, sizeof(g_game_msg),
                     "plugin file installed - out of memory editing boot_plugins.txt");
            return;
        }
        memcpy(cur, "\r\n", 3);
        cur_len = 2;
    }
    if (existed && boot_backup(cur, cur_len) != 0) {
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "plugin file installed, but the backup failed (%.44s) - not enabling",
                 g_wv_detail);
        free(cur);
        st_logf("sprx install: backup failed, boot entry not touched");
        return;
    }
    cap = (size_t)cur_len + strlen(SPRX_LINE) + 4;
    newtxt = (char *)malloc(cap);
    if (!newtxt) {
        free(cur);
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "plugin file installed - out of memory editing boot_plugins.txt");
        return;
    }
    r = st_bootcfg_add_line(cur, SPRX_LINE, newtxt, cap);
    if (r == 0) {
        g_boot_enabled = 1;
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "plugin installed + already enabled in boot_plugins.txt - reboot to load");
    } else if (r < 0) {
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "plugin file installed, but boot_plugins.txt was not edited (too large?)");
    } else if (write_verified(BOOT_PLUGINS_PATH, newtxt,
                              strlen(newtxt)) != 0) {
        /* Save the failure detail first: the restore write below
         * overwrites g_wv_detail with its own result. */
        char detail[64];
        int restored = 1;
        snprintf(detail, sizeof(detail), "%s", g_wv_detail);
        /* put the original bytes back (or drop the file we made) */
        if (existed)
            restored = (write_verified(BOOT_PLUGINS_PATH, cur,
                                       (size_t)cur_len) == 0);
        else
            remove(BOOT_PLUGINS_PATH);
        if (restored)
            snprintf(g_game_msg, sizeof(g_game_msg),
                     "boot_plugins.txt write FAILED (%.44s) - original restored, plugin NOT enabled",
                     detail);
        else
            snprintf(g_game_msg, sizeof(g_game_msg),
                     "boot_plugins.txt write + restore FAILED - verified backup is in the app folder");
    } else {
        g_boot_enabled = 1;
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "plugin installed + enabled in boot_plugins.txt - REBOOT to start logging");
    }
    free(newtxt);
    free(cur);
    st_logf("sprx install: %s", g_game_msg);
}

/* Copy the bundled SPRX to /dev_hdd0/plugins and verify it
 * byte-for-byte, then enable its boot entry. */
static void sprx_install(void) {
    long len = 0, back_len = 0;
    char *src = read_exact(ASSETS "sabertemp.sprx", &len);
    FILE *out;
    char *back;
    if (!src) {
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "sabertemp.sprx is not bundled with this build");
        return;
    }
    out = fopen(SPRX_DEST, "wb");
    if (!out) {
        free(src);
        snprintf(g_game_msg, sizeof(g_game_msg), "could not write %s", SPRX_DEST);
        return;
    }
    if (fwrite(src, 1, (size_t)len, out) != (size_t)len) {
        fclose(out);
        remove(SPRX_DEST);
        free(src);
        snprintf(g_game_msg, sizeof(g_game_msg), "write failed - partial file removed");
        return;
    }
    fclose(out);
    back = read_exact(SPRX_DEST, &back_len);
    if (!back || back_len != len || memcmp(src, back, (size_t)len) != 0) {
        free(back);
        free(src);
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "installed but VERIFY FAILED - not enabling it");
        st_logf("sprx install: %s", g_game_msg);
        return;
    }
    free(back);
    free(src);
    boot_enable();
}

/* Remove the logger: its boot_plugins.txt line first (same backup /
 * verified-write discipline), then the SPRX file itself, so no boot
 * state ever points at a deleted plugin. */
static void sprx_remove(void) {
    long cur_len = 0;
    char *cur = read_text_exact(BOOT_PLUGINS_PATH, &cur_len);
    int line_removed = 0, file_removed = 0;
    if (!cur && file_len(BOOT_PLUGINS_PATH) >= 0) {
        /* Exists but unreadable: leave both the boot entry and the
         * plugin file alone rather than half-remove the logger. */
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "boot_plugins.txt could not be read - nothing removed");
        st_logf("sprx remove: %s", g_game_msg);
        return;
    }
    if (cur && (long)strlen(cur) != cur_len) {
        free(cur);
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "boot_plugins.txt looks corrupt - nothing removed");
        st_logf("sprx remove: %s", g_game_msg);
        return;
    }
    if (cur) {
        char *newtxt = (char *)malloc((size_t)cur_len + 1);
        if (newtxt) {
            int r = st_bootcfg_remove_line(cur, SPRX_LINE, newtxt,
                                           (size_t)cur_len + 1);
            if (r > 0) {
                if (boot_backup(cur, cur_len) != 0) {
                    snprintf(g_game_msg, sizeof(g_game_msg),
                             "boot_plugins.txt backup failed (%.44s) - not removing",
                             g_wv_detail);
                    free(newtxt);
                    free(cur);
                    st_logf("sprx remove: %s", g_game_msg);
                    return;
                }
                if (write_verified(BOOT_PLUGINS_PATH, newtxt,
                                   strlen(newtxt)) != 0) {
                    char detail[64];
                    int restored;
                    snprintf(detail, sizeof(detail), "%s", g_wv_detail);
                    restored = (write_verified(BOOT_PLUGINS_PATH, cur,
                                               (size_t)cur_len) == 0);
                    if (restored)
                        snprintf(g_game_msg, sizeof(g_game_msg),
                                 "boot_plugins.txt write FAILED (%.44s) - original restored",
                                 detail);
                    else
                        snprintf(g_game_msg, sizeof(g_game_msg),
                                 "boot_plugins.txt write + restore FAILED - verified backup is in the app folder");
                    free(newtxt);
                    free(cur);
                    st_logf("sprx remove: %s", g_game_msg);
                    return;
                }
                line_removed = 1;
            }
            free(newtxt);
        }
        free(cur);
    }
    if (remove(SPRX_DEST) == 0) file_removed = 1;
    if (line_removed || file_removed) {
        g_boot_enabled = 0;
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "logger removed - REBOOT to unload it");
    } else {
        snprintf(g_game_msg, sizeof(g_game_msg),
                 "logger was not installed");
    }
    st_logf("sprx remove: %s", g_game_msg);
}

static void draw_game(SDL_Surface *s) {
    char line[224], v[64];
    int y = 128;
    draw_header(s, "GAME TEMPS");
    if (!g_game_loaded) game_reload();
    if (g_game.found) {
        st_fmt_hms(g_game.duration_s, v, sizeof(v));
        snprintf(line, sizeof(line), "LAST SESSION   %s - %d samples%s",
                 v, g_game.samples, g_game.complete ? "" : " (no end marker)");
        ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;
        snprintf(line, sizeof(line), "PEAK CPU       %d C (%d F)",
                 g_game.peak_cpu, st_temp_f(g_game.peak_cpu));
        ui_text(s, 48, y, 26, temp_color(g_game.peak_cpu), line); y += 40;
        snprintf(line, sizeof(line), "PEAK RSX       %d C (%d F)",
                 g_game.peak_rsx, st_temp_f(g_game.peak_rsx));
        ui_text(s, 48, y, 26, temp_color(g_game.peak_rsx), line); y += 40;
        snprintf(line, sizeof(line), "AVERAGE        CPU %d C - RSX %d C",
                 g_game.avg_cpu, g_game.avg_rsx);
        ui_text(s, 48, y, 26, COL_TEXT, line); y += 52;
    } else {
        ui_text(s, 48, y, 26, COL_DIM, "No game sessions logged yet."); y += 40;
        ui_text(s, 48, y, 18, COL_DIM,
                "The companion plugin logs temps every 10 s while you play.");
        y += 52;
    }
    snprintf(line, sizeof(line), "PLUGIN FILE    %s",
             file_exists2(SPRX_DEST) ? "installed in /dev_hdd0/plugins"
                                     : "not installed");
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;
    snprintf(line, sizeof(line), "BOOT ENTRY     %s",
             g_boot_enabled ? "enabled in boot_plugins.txt" : "not enabled");
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;
    snprintf(line, sizeof(line), "LOG FILE       %s",
             file_exists2(GAME_LOG_PATH) ? GAME_LOG_PATH : "none yet");
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 52;
    ui_text(s, 48, y, 18, COL_DIM,
            "X: install/update + enable - SQUARE: remove - TRIANGLE: re-read the log - CIRCLE: back");
    y += 30;
    ui_text(s, 48, y, 18, COL_DIM,
            "Install copies the logger and enables its boot entry here - it starts on the next reboot.");
    y += 30;
    if (g_game_msg[0]) ui_text(s, 48, y, 18, COL_ACCENT, g_game_msg);
}

/* ---------------- HDD check ---------------- */
static void hdd_start(void) {
    remove(HDD_TMP);   /* clear any stale temp from a crashed session */
    g_hdd_error = 0;
    g_hdd_have_write = 0;
    g_hdd_have_read = 0;
    g_hdd_phase = ST_HDD_WRITE;
    g_hdd_test = st_hddtest_begin(HDD_TMP, HDD_TEST_BYTES, ST_HDD_WRITE);
    if (!g_hdd_test) {
        g_hdd_error = 1;
        snprintf(g_hdd_msg, sizeof(g_hdd_msg), "could not create the temp file");
        return;
    }
    snprintf(g_hdd_msg, sizeof(g_hdd_msg), "writing test file...");
    st_logf("hdd test start (%llu bytes)", (unsigned long long)HDD_TEST_BYTES);
}

/* advance the chunked test; called every frame while it runs */
static void hdd_pump(void) {
    int r, i;
    if (!g_hdd_test) return;
    for (i = 0; i < 4; i++) {           /* up to 4 chunks per frame */
        r = st_hddtest_step(g_hdd_test);
        if (r < 0) {
            st_hddtest_abort(g_hdd_test);
            g_hdd_test = NULL;
            g_hdd_error = 1;
            snprintf(g_hdd_msg, sizeof(g_hdd_msg),
                     g_hdd_phase == ST_HDD_WRITE ? "write failed - temp file removed"
                                                 : "read/verify failed - temp file removed");
            st_logf("hdd test FAILED phase=%d", (int)g_hdd_phase);
            return;
        }
        if (r == 0) {
            if (g_hdd_phase == ST_HDD_WRITE) {
                g_hdd_write_x100 = st_hddtest_speed_x100(g_hdd_test);
                g_hdd_have_write = 1;
                st_hddtest_end(g_hdd_test, 1 /* keep for read phase */);
                g_hdd_phase = ST_HDD_READ;
                g_hdd_test = st_hddtest_begin(HDD_TMP, HDD_TEST_BYTES, ST_HDD_READ);
                snprintf(g_hdd_msg, sizeof(g_hdd_msg), "reading back + verifying...");
                if (!g_hdd_test) {
                    g_hdd_error = 1;
                    remove(HDD_TMP);
                    snprintf(g_hdd_msg, sizeof(g_hdd_msg), "could not reopen the temp file");
                    return;
                }
            } else {
                g_hdd_read_x100 = st_hddtest_speed_x100(g_hdd_test);
                g_hdd_have_read = 1;
                st_hddtest_end(g_hdd_test, 0 /* delete temp */);
                g_hdd_test = NULL;
                snprintf(g_hdd_msg, sizeof(g_hdd_msg), "done - temp file deleted");
                {
                    char a[32], b[32];
                    st_fmt_speed(g_hdd_write_x100, a, sizeof(a));
                    st_fmt_speed(g_hdd_read_x100, b, sizeof(b));
                    st_logf("hdd test done write=%s read=%s", a, b);
                }
            }
            return;
        }
    }
}

static void hdd_cancel(void) {
    if (g_hdd_test) {
        st_hddtest_abort(g_hdd_test);
        g_hdd_test = NULL;
        snprintf(g_hdd_msg, sizeof(g_hdd_msg), "cancelled - temp file removed");
        st_logf("hdd test cancelled");
    }
}

static void draw_hdd(SDL_Surface *s) {
    char line[224], v[64];
    int y = 128;
    draw_header(s, "HDD CHECK");
    if (g_hdd_ok) {
        char fb[32], tb[32];
        st_fmt_bytes(g_hdd_free, fb, sizeof(fb));
        st_fmt_bytes(g_hdd_total, tb, sizeof(tb));
        if (g_hdd_total > 0)
            snprintf(line, sizeof(line), "SPACE          %s free of %s", fb, tb);
        else
            snprintf(line, sizeof(line), "SPACE          %s free", fb);
    } else snprintf(line, sizeof(line), "SPACE          n/a");
    ui_text(s, 48, y, 26, COL_TEXT, line); y += 52;

    if (g_hdd_test) {
        uint64_t done = st_hddtest_done_bytes(g_hdd_test);
        uint64_t tot = st_hddtest_total_bytes(g_hdd_test);
        snprintf(line, sizeof(line), "%s  %llu / %llu MB",
                 g_hdd_phase == ST_HDD_WRITE ? "WRITING" : "READING",
                 (unsigned long long)(done / 1048576),
                 (unsigned long long)(tot / 1048576));
        ui_text(s, 48, y, 26, COL_ACCENT, line); y += 36;
        ui_rect(s, 48, y, 900, 18, COL_PANEL);
        if (tot) ui_rect(s, 48, y, (int)(900ull * done / tot), 18, COL_ACCENT);
        y += 44;
    }
    if (g_hdd_have_write) {
        st_fmt_speed(g_hdd_write_x100, v, sizeof(v));
        snprintf(line, sizeof(line), "WRITE SPEED    %s (128 MB, verified)", v);
        ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;
    }
    if (g_hdd_have_read) {
        st_fmt_speed(g_hdd_read_x100, v, sizeof(v));
        snprintf(line, sizeof(line), "READ SPEED     %s (sequential)", v);
        ui_text(s, 48, y, 26, COL_TEXT, line); y += 40;
    }
    if (!g_hdd_have_write && !g_hdd_test) {
        ui_text(s, 48, y, 18, COL_DIM,
                "Writes a 128 MB test file inside SaberTemp's own folder,");
        y += 28;
        ui_text(s, 48, y, 18, COL_DIM,
                "reads it back with verification, then deletes it.");
        y += 40;
    }
    if (g_hdd_msg[0])
        ui_text(s, 48, y, 18, g_hdd_error ? COL_BAD : COL_ACCENT, g_hdd_msg);
    y += 48;
    ui_text(s, 48, y, 18, COL_DIM,
            g_hdd_test ? "CIRCLE cancels (temp file is removed)"
                       : "X: run the test - CIRCLE: back");
}

/* ---------------- system check ---------------- */
static void chk_line(SDL_Surface *s, int y, const char *name,
                     const char *value, StChkStatus st) {
    Uint32 col = COL_DIM;
    if (st == ST_CHK_OK) col = COL_GOOD;
    else if (st == ST_CHK_WARN) col = COL_WARN;
    else if (st == ST_CHK_INFO) col = COL_ACCENT;
    ui_text(s, 48, y, 26, COL_TEXT, name);
    ui_text(s, 430, y, 26, COL_TEXT, value);
    ui_text(s, 1090, y, 26, col, st_chk_name(st));
}

static void draw_syscheck(SDL_Surface *s) {
    char line[160], v[96];
    int y = 128;
    draw_header(s, "SYSTEM CHECK");
    /* temps */
    if (g_cpu >= 0) {
        snprintf(v, sizeof(v), "CPU %d C / RSX %d C", g_cpu, g_rsx);
        chk_line(s, y, "TEMPERATURES", v, st_chk_temps(g_cpu, g_rsx));
    } else chk_line(s, y, "TEMPERATURES", "unreadable", st_chk_temps(-1, -1));
    y += 42;
    /* fan */
    if (g_fan >= 0) {
        snprintf(v, sizeof(v), "%d%%%s", g_fan, g_fan_policy ? " - policy readable" : "");
        chk_line(s, y, "FAN", v, st_chk_fan(g_fan, g_fan_policy != NULL));
    } else chk_line(s, y, "FAN", "unreadable", st_chk_fan(-1, 0));
    y += 42;
    /* hdd space */
    if (g_hdd_ok) {
        char fb[32], tb[32];
        st_fmt_bytes(g_hdd_free, fb, sizeof(fb));
        st_fmt_bytes(g_hdd_total, tb, sizeof(tb));
        if (g_hdd_total > 0)
            snprintf(v, sizeof(v), "%s free of %s", fb, tb);
        else
            snprintf(v, sizeof(v), "%s free (total n/a)", fb);
        chk_line(s, y, "HDD SPACE", v, st_chk_hdd_space(g_hdd_free, g_hdd_total, 1));
    } else chk_line(s, y, "HDD SPACE", "unreadable", st_chk_hdd_space(0, 0, 0));
    y += 42;
    /* hdd speed */
    if (g_hdd_have_write && g_hdd_have_read) {
        char a[32], b[32];
        st_fmt_speed(g_hdd_write_x100, a, sizeof(a));
        st_fmt_speed(g_hdd_read_x100, b, sizeof(b));
        snprintf(v, sizeof(v), "W %s / R %s", a, b);
        chk_line(s, y, "HDD SPEED", v, st_chk_hdd_speed(g_hdd_read_x100, g_hdd_write_x100, 1));
    } else chk_line(s, y, "HDD SPEED", "run HDD CHECK first", st_chk_hdd_speed(0, 0, 0));
    y += 42;
    /* firmware */
    if (g_fw_ok || g_fw_cfw[0]) {
        snprintf(v, sizeof(v), "%s%s%s", g_fw_ok ? g_fw_ver : "?",
                 g_fw_cfw[0] ? " - " : "", g_fw_cfw);
        chk_line(s, y, "FIRMWARE", v, st_chk_firmware(1));
    } else chk_line(s, y, "FIRMWARE", "not identified", st_chk_firmware(0));
    y += 42;
    /* overclock */
    if (g_oc.present && g_oc.parsed) {
        snprintf(v, sizeof(v), "%d / %d MHz", g_oc.core_mhz, g_oc.mem_mhz);
        chk_line(s, y, "OVERCLOCK", v, st_chk_overclock(&g_oc));
    } else if (g_oc.present) {
        chk_line(s, y, "OVERCLOCK", "file present, values unreadable",
                 st_chk_overclock(&g_oc));
    } else chk_line(s, y, "OVERCLOCK", "stock clocks", st_chk_overclock(&g_oc));
    y += 42;
    /* network */
    if (g_ip_ok) {
        snprintf(v, sizeof(v), "%s", g_ip);
        chk_line(s, y, "NETWORK", v, st_chk_network(1));
    } else chk_line(s, y, "NETWORK", "no IP address", st_chk_network(0));
    y += 42;
    /* memory */
    if (g_mem_ok) {
        char fb[32], tb[32];
        st_fmt_bytes(g_mem_avail, fb, sizeof(fb));
        st_fmt_bytes(g_mem_total, tb, sizeof(tb));
        snprintf(v, sizeof(v), "%s free of %s", fb, tb);
        chk_line(s, y, "MEMORY", v, st_chk_memory(1));
    } else chk_line(s, y, "MEMORY", "unreadable", st_chk_memory(0));
    y += 52;
    (void)line;
    ui_text(s, 48, y, 18, COL_DIM,
            "Only measured values are graded - anything else says n/a. CIRCLE: back");
}

/* ---------------- input ---------------- */
static void handle_input(Uint32 pressed) {
    switch (g_screen) {
    case SCR_DASH:
        if (pressed & B_LEFT) g_menu_sel = (g_menu_sel + 3) % 4;
        if (pressed & B_RIGHT) g_menu_sel = (g_menu_sel + 1) % 4;
        if (pressed & B_CROSS) {
            if (g_menu_sel == 0) g_screen = SCR_STRESS_MENU;
            else if (g_menu_sel == 1) { g_game_loaded = 0; g_screen = SCR_GAME; }
            else if (g_menu_sel == 2) g_screen = SCR_HDD;
            else g_screen = SCR_SYSCHECK;
        }
        break;
    case SCR_STRESS_MENU:
        if (pressed & B_UP)
            g_test_mode = (StStressMode)((g_test_mode + 2) % 3);
        if (pressed & B_DOWN)
            g_test_mode = (StStressMode)((g_test_mode + 1) % 3);
        if (pressed & B_LEFT) g_duration_idx = (g_duration_idx + 3) % 4;
        if (pressed & B_RIGHT) g_duration_idx = (g_duration_idx + 1) % 4;
        if (pressed & B_CROSS) stress_begin();
        if (pressed & B_CIRCLE) g_screen = SCR_DASH;
        break;
    case SCR_STRESS_RUN:
        if (pressed & B_CIRCLE) stress_finish(ST_VERDICT_USER);
        break;
    case SCR_STRESS_RESULT:
        if (pressed & (B_CROSS | B_CIRCLE)) g_screen = SCR_DASH;
        break;
    case SCR_GAME:
        if (pressed & B_CROSS) sprx_install();
        if (pressed & B_SQUARE) sprx_remove();
        if (pressed & B_TRI) game_reload();
        if (pressed & B_CIRCLE) g_screen = SCR_DASH;
        break;
    case SCR_HDD:
        if (g_hdd_test) {
            if (pressed & B_CIRCLE) hdd_cancel();
        } else {
            if (pressed & B_CROSS) hdd_start();
            if (pressed & B_CIRCLE) g_screen = SCR_DASH;
        }
        break;
    case SCR_SYSCHECK:
        if (pressed & B_CIRCLE) g_screen = SCR_DASH;
        break;
    }
}

static void draw(SDL_Surface *s) {
    switch (g_screen) {
    case SCR_DASH: draw_dash(s); break;
    case SCR_STRESS_MENU: draw_stress_menu(s); break;
    case SCR_STRESS_RUN: draw_stress_run(s); break;
    case SCR_STRESS_RESULT: draw_stress_result(s); break;
    case SCR_GAME: draw_game(s); break;
    case SCR_HDD: draw_hdd(s); break;
    case SCR_SYSCHECK: draw_syscheck(s); break;
    }
    if (g_exit_hold_since) {
        ui_text(s, 470, 690, 18, COL_ACCENT, "Keep holding START+SELECT to exit");
    }
}

int main(int argc, char **argv) {
    SDL_Surface *screen;
    int running = 1;
    int presented = 0;
    Uint32 last_slow = 0;
    (void)argc;
    (void)argv;

    st_boot("boot: main entered");
    if (SDL_Init(display_init_flags() | SDL_INIT_TIMER)) return 1;
    st_boot("boot: sdl ok");
    if (runtime_init()) { SDL_Quit(); return 4; }
    st_boot("boot: runtime ok");

    g_log = fopen(ASSETS "st.log", "a");
    st_logf("--- %s v%s start ---", ST_APP_NAME, ST_VERSION);

    screen = display_open();
    if (!screen) {
        st_logf("display_open failed");
        display_close(); runtime_shutdown(); SDL_Quit();
        return 2;
    }
    st_boot("boot: display ok");
    if (ui_font_open(ASSETS "fonts/NotoSans-Regular.ttf")) {
        st_logf("font open failed");
        display_close(); runtime_shutdown(); SDL_Quit();
        return 3;
    }
    st_boot("boot: font ok");
    if (ioPadInit(7) != 0) {
        st_logf("ioPadInit failed");
        ui_font_close(); display_close(); runtime_shutdown(); SDL_Quit();
        return 5;
    }
    st_boot("boot: pad ok");
    /* Network bring-up for the IP read. ORDER IS LOAD-BEARING:
     * netInitialize() before netCtlInit() (see st_net_init in
     * sensors.c) - v1.00 called netCtlInit() alone here and the
     * console hard-froze at exactly this point. Failure just means
     * the IP line reads n/a. */
    st_boot("boot: net begin");
    if (st_net_init() == 0) st_boot("boot: net ok");
    else st_boot("boot: net FAILED - IP will read n/a");

    refresh_slow();
    last_slow = SDL_GetTicks();
    st_boot("boot: entering main loop");

    while (running) {
        Uint32 frame_start = SDL_GetTicks();
        Uint32 mask, pressed, elapsed;
        sysUtilCheckCallback();
        if (runtime_exit_requested()) break;
        mask = read_pad_mask();
        pressed = mask & ~g_prev_mask;
        if (exit_gesture(mask, frame_start)) running = 0;

        handle_input(pressed);
        if (g_screen == SCR_HDD) hdd_pump();
        if (g_screen == SCR_STRESS_RUN)
            g_run_elapsed = st_elapsed(g_run_start, frame_start / 1000);

        if (frame_start - last_slow >= 1000) {
            last_slow = frame_start;
            if (g_screen == SCR_STRESS_RUN) stress_sample();
            else if (g_screen == SCR_DASH || g_screen == SCR_STRESS_MENU ||
                     g_screen == SCR_SYSCHECK)
                refresh_slow();
        }

        draw(screen);
        g_prev_mask = mask;
        if (display_present()) break;
        if (!presented) { presented = 1; st_boot("boot: first frame presented"); }
        elapsed = SDL_GetTicks() - frame_start;
        if (elapsed < 16) SDL_Delay(16 - elapsed);
    }

    /* abort-safe cleanup: never leave load threads running or the
     * HDD temp file behind, on any exit path */
    if (st_stress_running()) {
        st_logf("RUN END mode=%s verdict=APP-EXIT elapsed=%us",
                st_mode_name(g_test_mode), (unsigned)g_run_elapsed);
        st_stress_stop();
    }
    if (g_hdd_test) hdd_cancel();
    remove(HDD_TMP);

    st_logf("exit");
    ioPadEnd();
    ui_font_close();
    display_close();
    runtime_shutdown();
    SDL_Quit();
    if (g_log) fclose(g_log);
    return 0;
}
