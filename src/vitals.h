#ifndef ST_VITALS_H
#define ST_VITALS_H
/* SaberTemp pure logic: no PS3 headers, no SDL. Everything in here is
 * host-testable (tests/test_vitals.c) and shared by the dashboard,
 * the stress engine, the game-log reader and the system check. */
#include <stddef.h>
#include <stdint.h>

/* ---- thermal thresholds (degrees C) ----
 * Scene practice for sustained load on PS3 (65nm RSX included):
 * keep RSX/CELL under ~80C; webMAN's dynamic fan control targets
 * 68-82C depending on profile and Evilnat's own OC guidance treats
 * mid-80s as the danger zone. We warn at 80 and hard-abort at 85. */
#define ST_TEMP_WARN_C   80
#define ST_TEMP_ABORT_C  85
/* Consecutive failed sensor reads (at 1 Hz) before the stress load
 * is stopped blind: running load with no thermal visibility is the
 * one thing this app must never do. */
#define ST_SENSOR_FAIL_LIMIT 5

/* ---- overclock.txt ---- */
typedef struct {
    int present;   /* file exists */
    int parsed;    /* two clock values were read */
    int core_mhz;  /* RSX core clock, e.g. 600 */
    int mem_mhz;   /* RSX memory clock, e.g. 750 */
} StOcInfo;
/* Parse the file body (two integers, normally one per line: core then
 * memory). Tolerates CRLF, blank lines and extra whitespace. Returns
 * 1 when both values parsed. Garbage or a single value -> 0. */
int st_oc_parse(const char *text, StOcInfo *out);

/* ---- formatting ---- */
int st_temp_f(int celsius);                    /* rounded Fahrenheit */
void st_fmt_bytes(uint64_t bytes, char *buf, size_t cap);   /* "412.3 GB" */
void st_fmt_uptime(uint64_t secs, char *buf, size_t cap);   /* "2d 03:04:05" / "03:04:05" */
void st_fmt_hms(uint64_t secs, char *buf, size_t cap);      /* "12:34" mm:ss or "1:02:03" */

/* ---- stress run tracking ---- */
typedef enum {
    ST_MODE_CPU = 0,
    ST_MODE_RSX = 1,
    ST_MODE_COMBINED = 2
} StStressMode;
const char *st_mode_name(StStressMode m);      /* "CPU" / "RSX" / "COMBINED" */

typedef enum {
    ST_VERDICT_NONE = 0,
    ST_VERDICT_COMPLETED,
    ST_VERDICT_USER,
    ST_VERDICT_ABORT_TEMP,
    ST_VERDICT_ABORT_SENSOR
} StVerdict;
const char *st_verdict_name(StVerdict v);

typedef enum {
    ST_FEED_OK = 0,       /* keep going */
    ST_FEED_ABORT_TEMP,   /* a sensor hit the hard ceiling */
    ST_FEED_ABORT_SENSOR  /* sensors unreadable too long: fail safe */
} StFeedResult;

typedef struct {
    int peak_cpu, peak_rsx;   /* -1 until a valid sample arrives */
    int peak_fan;             /* -1 until a valid sample arrives */
    int warn;                 /* latched once either sensor >= WARN */
    int samples;              /* valid paired samples counted */
    int fail_streak;          /* consecutive failed reads */
} StStressTrack;
void st_stress_init(StStressTrack *t);
/* Feed one 1 Hz sample. cpu_ok/rsx_ok say whether that sensor read
 * succeeded this tick. Returns what the engine should do. Peaks only
 * ever move on valid readings. A tick where either sensor failed
 * counts toward the fail-safe streak and updates no peaks. */
StFeedResult st_stress_feed(StStressTrack *t, int cpu_ok, int cpu_c,
                            int rsx_ok, int rsx_c, int fan_pct);
/* Duration math: elapsed seconds clamped to [0, duration]. */
uint32_t st_elapsed(uint32_t start_s, uint32_t now_s);
int st_time_done(uint32_t start_s, uint32_t now_s, uint32_t duration_s);

/* ---- game-session log (written by sabertemp.sprx) ----
 * Line format (one per sample, ~10 s apart):
 *   STG <boot_seconds> <cpu_c> <rsx_c>
 * Session markers:
 *   STG START <boot_seconds>
 *   STG END <boot_seconds>
 * Anything else is ignored (corrupt lines never break parsing). */
typedef struct {
    int found;          /* a session with at least one sample exists */
    int complete;       /* the last session has an END marker */
    uint32_t start_ts, end_ts;
    uint32_t duration_s;
    int peak_cpu, peak_rsx;
    int avg_cpu, avg_rsx;   /* rounded means over the session */
    int samples;
} StGameSession;
/* Parse a whole log file body; reports the LAST session in it. */
void st_game_parse(const char *text, StGameSession *out);

/* ---- boot_plugins.txt editing (pure text transforms) ----
 * The Game Temps install/remove actions rewrite
 * /dev_hdd0/boot_plugins.txt through these: given the file's
 * current text they produce the new text, byte-preserving apart
 * from the one line added or removed, so the caller can back the
 * file up, write the result, read it back and byte-compare. A line
 * matches when its content - minus one trailing CR, so CRLF files
 * work - equals the given path exactly (no substring matches). */
/* 1 when the exact line is present in text, else 0. */
int st_bootcfg_has_line(const char *text, const char *line);
/* Write text + line into out. Returns 1 when the line was added,
 * 0 when it was already present (out = copy of text), -1 on bad
 * arguments or when out is too small (cap includes the NUL). When
 * text does not end with a newline, one is inserted before the
 * new line; the added line always ends with "\n". */
int st_bootcfg_add_line(const char *text, const char *line,
                        char *out, size_t cap);
/* Write text with every occurrence of line removed into out.
 * Returns 1 when at least one line was removed, 0 when the line
 * was absent (out = copy of text), -1 on bad arguments or a too
 * small out. Everything else is preserved byte-for-byte,
 * including other lines' CRLF endings. */
int st_bootcfg_remove_line(const char *text, const char *line,
                           char *out, size_t cap);

/* ---- verified file write ----
 * st_write_verified() puts data[0..len) into path and proves by
 * readback byte-compare that the file on disk holds exactly those
 * bytes. The bytes are staged in a sibling temp file ("<path>.tmp")
 * and verified there first; the destination itself is then written
 * DIRECTLY (fopen "wb" + fwrite + fflush + fclose) and verified
 * again. It deliberately never rename()s over the destination:
 * lv2's rename refuses to replace an existing file, which is what
 * broke the boot_plugins.txt edit in SaberTemp v1.01 - the backup
 * copy (fresh destination) succeeded through the same code while
 * the live file (existing destination) failed at the rename, and
 * the console's directory timestamps showed the temp file had been
 * created and removed in /dev_hdd0 without the target ever being
 * touched. Callers keep a verified backup of the previous content
 * and pass it back through this function to restore on failure.
 * Returns 0 on success; on failure returns one of the ST_WV_*
 * step codes below (negative) and, when errno_out is not NULL,
 * stores the errno captured at the failing call (0 when the step
 * is a verify mismatch rather than a failed call). */
#define ST_WV_OK          0
#define ST_WV_PATH     (-1)  /* bad arguments / path too long */
#define ST_WV_TMP_OPEN (-2)  /* could not create the temp file */
#define ST_WV_TMP_WRITE (-3) /* short write to the temp file */
#define ST_WV_TMP_CLOSE (-4) /* fclose of the temp file failed */
#define ST_WV_TMP_VERIFY (-5) /* temp readback mismatch */
#define ST_WV_OPEN     (-6)  /* could not open the destination */
#define ST_WV_WRITE    (-7)  /* short write to the destination */
#define ST_WV_FLUSH    (-8)  /* fflush of the destination failed */
#define ST_WV_CLOSE    (-9)  /* fclose of the destination failed */
#define ST_WV_VERIFY   (-10) /* destination readback mismatch */
int st_write_verified(const char *path, const char *data, size_t len,
                      int *errno_out);
/* Short stable name for a step code ("tmp-open", "write", ...),
 * for logs and on-screen failure messages. Never NULL. */
const char *st_wv_step_name(int rc);

/* ---- HDD speed math ---- */
/* Megabytes per second, 2-decimal fixed point x100 (e.g. 1234 = 12.34).
 * Zero time or zero bytes -> 0. */
uint32_t st_speed_x100(uint64_t bytes, uint64_t elapsed_ms);
void st_fmt_speed(uint32_t speed_x100, char *buf, size_t cap); /* "12.34 MB/s" */

/* ---- system check verdicts ---- */
typedef enum { ST_CHK_OK = 0, ST_CHK_INFO, ST_CHK_WARN, ST_CHK_NA } StChkStatus;
const char *st_chk_name(StChkStatus s);
/* Each takes measured values (-1 / NULL = not measured) and returns
 * the honest status for that checklist line. */
StChkStatus st_chk_temps(int cpu_c, int rsx_c);
StChkStatus st_chk_fan(int fan_pct, int policy_known);
StChkStatus st_chk_hdd_space(uint64_t free_b, uint64_t total_b, int known);
StChkStatus st_chk_hdd_speed(uint32_t read_x100, uint32_t write_x100, int measured);
StChkStatus st_chk_firmware(int identified);
StChkStatus st_chk_overclock(const StOcInfo *oc);
StChkStatus st_chk_network(int has_ip);
StChkStatus st_chk_memory(int known);

#endif
