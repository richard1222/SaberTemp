#include "vitals.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>

/* ---------------- overclock.txt ---------------- */

int st_oc_parse(const char *text, StOcInfo *out) {
    long vals[2];
    int n = 0;
    const char *p;
    if (!out) return 0;
    out->present = 0;
    out->parsed = 0;
    out->core_mhz = 0;
    out->mem_mhz = 0;
    if (!text) return 0;
    out->present = 1;
    p = text;
    while (*p && n < 2) {
        char *end;
        long v;
        /* skip separators: whitespace, commas, labels like "core:" are
         * NOT skipped - a label means the number after it still counts
         * only if it is a bare value; strtol handles leading spaces. */
        while (*p && (isspace((unsigned char)*p) || *p == ','))
            p++;
        if (!*p) break;
        v = strtol(p, &end, 10);
        if (end == p) {
            /* not a number here: bail out, this file is not the
             * plain two-value format we understand */
            return 0;
        }
        if (v < 50 || v > 5000) return 0;  /* implausible clock */
        vals[n++] = v;
        p = end;
    }
    if (n != 2) return 0;
    out->core_mhz = (int)vals[0];
    out->mem_mhz = (int)vals[1];
    out->parsed = 1;
    return 1;
}

/* ---------------- formatting ---------------- */

int st_temp_f(int celsius) {
    /* C*9/5+32 with rounding, no float needed */
    int n = celsius * 9;
    int q = (n >= 0) ? (n + 2) / 5 : (n - 2) / 5;
    return q + 32;
}

void st_fmt_bytes(uint64_t bytes, char *buf, size_t cap) {
    static const char *units[] = { "B", "KB", "MB", "GB", "TB" };
    uint64_t v = bytes;
    int u = 0;
    if (!buf || cap == 0) return;
    while (v >= 1024 && u < 4) { v = (v + 512) / 1024; u++; }
    if (u == 0) {
        snprintf(buf, cap, "%llu B", (unsigned long long)bytes);
        return;
    }
    /* one decimal: recompute with remainder for a stable display */
    {
        uint64_t div = 1;
        int i;
        uint64_t whole, frac;
        for (i = 0; i < u; i++) div *= 1024;
        whole = bytes / div;
        frac = (bytes % div) * 10 / div;
        snprintf(buf, cap, "%llu.%llu %s",
                 (unsigned long long)whole, (unsigned long long)frac,
                 units[u]);
    }
}

void st_fmt_uptime(uint64_t secs, char *buf, size_t cap) {
    uint64_t d, h, m, s;
    if (!buf || cap == 0) return;
    d = secs / 86400; h = (secs % 86400) / 3600;
    m = (secs % 3600) / 60; s = secs % 60;
    if (d > 0)
        snprintf(buf, cap, "%llud %02llu:%02llu:%02llu",
                 (unsigned long long)d, (unsigned long long)h,
                 (unsigned long long)m, (unsigned long long)s);
    else
        snprintf(buf, cap, "%02llu:%02llu:%02llu",
                 (unsigned long long)h, (unsigned long long)m,
                 (unsigned long long)s);
}

void st_fmt_hms(uint64_t secs, char *buf, size_t cap) {
    uint64_t h, m, s;
    if (!buf || cap == 0) return;
    h = secs / 3600; m = (secs % 3600) / 60; s = secs % 60;
    if (h > 0)
        snprintf(buf, cap, "%llu:%02llu:%02llu",
                 (unsigned long long)h, (unsigned long long)m,
                 (unsigned long long)s);
    else
        snprintf(buf, cap, "%llu:%02llu",
                 (unsigned long long)m, (unsigned long long)s);
}

/* ---------------- stress tracking ---------------- */

const char *st_mode_name(StStressMode m) {
    switch (m) {
    case ST_MODE_CPU: return "CPU";
    case ST_MODE_RSX: return "RSX";
    default: return "COMBINED";
    }
}

const char *st_verdict_name(StVerdict v) {
    switch (v) {
    case ST_VERDICT_COMPLETED: return "COMPLETED";
    case ST_VERDICT_USER: return "STOPPED BY USER";
    case ST_VERDICT_ABORT_TEMP: return "ABORTED-TEMP";
    case ST_VERDICT_ABORT_SENSOR: return "ABORTED-SENSOR";
    default: return "NONE";
    }
}

void st_stress_init(StStressTrack *t) {
    if (!t) return;
    t->peak_cpu = -1;
    t->peak_rsx = -1;
    t->peak_fan = -1;
    t->warn = 0;
    t->samples = 0;
    t->fail_streak = 0;
}

StFeedResult st_stress_feed(StStressTrack *t, int cpu_ok, int cpu_c,
                            int rsx_ok, int rsx_c, int fan_pct) {
    if (!t) return ST_FEED_ABORT_SENSOR;
    if (!cpu_ok || !rsx_ok) {
        t->fail_streak++;
        if (t->fail_streak >= ST_SENSOR_FAIL_LIMIT)
            return ST_FEED_ABORT_SENSOR;
        return ST_FEED_OK;
    }
    t->fail_streak = 0;
    t->samples++;
    if (t->peak_cpu < 0 || cpu_c > t->peak_cpu) t->peak_cpu = cpu_c;
    if (t->peak_rsx < 0 || rsx_c > t->peak_rsx) t->peak_rsx = rsx_c;
    if (fan_pct >= 0 && (t->peak_fan < 0 || fan_pct > t->peak_fan))
        t->peak_fan = fan_pct;
    if (cpu_c >= ST_TEMP_WARN_C || rsx_c >= ST_TEMP_WARN_C)
        t->warn = 1;
    if (cpu_c >= ST_TEMP_ABORT_C || rsx_c >= ST_TEMP_ABORT_C)
        return ST_FEED_ABORT_TEMP;
    return ST_FEED_OK;
}

uint32_t st_elapsed(uint32_t start_s, uint32_t now_s) {
    if (now_s < start_s) return 0;   /* clock stepped back: never negative */
    return now_s - start_s;
}

int st_time_done(uint32_t start_s, uint32_t now_s, uint32_t duration_s) {
    return st_elapsed(start_s, now_s) >= duration_s;
}

/* ---------------- game-session log ---------------- */

void st_game_parse(const char *text, StGameSession *out) {
    /* accumulate the current session; each START resets it, and the
     * last session in the file is the one reported */
    uint32_t cur_start = 0, cur_end = 0;
    long long sum_cpu = 0, sum_rsx = 0;
    int count = 0, pk_cpu = -1, pk_rsx = -1, complete = 0, in_session = 0;
    const char *p;
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->peak_cpu = -1;
    out->peak_rsx = -1;
    if (!text) return;
    p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[96];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = 0;
        if (strncmp(line, "STG START ", 10) == 0) {
            cur_start = (uint32_t)strtoul(line + 10, NULL, 10);
            cur_end = 0;
            sum_cpu = sum_rsx = 0;
            count = 0; pk_cpu = pk_rsx = -1;
            complete = 0; in_session = 1;
        } else if (strncmp(line, "STG END ", 8) == 0) {
            /* END marks completeness only: session duration is the
             * span between the first and last SAMPLE timestamps */
            if (in_session) complete = 1;
        } else if (strncmp(line, "STG ", 4) == 0) {
            char *end;
            uint32_t ts;
            long c, r;
            ts = (uint32_t)strtoul(line + 4, &end, 10);
            if (end != line + 4) {
                c = strtol(end, &end, 10);
                r = strtol(end, &end, 10);
                /* plausible sensor values only */
                if (c >= 0 && c <= 130 && r >= 0 && r <= 130) {
                    if (!in_session) {
                        /* samples without a START marker: treat the
                         * first sample as an implicit session start */
                        in_session = 1;
                        cur_start = ts;
                        cur_end = 0; complete = 0;
                        sum_cpu = sum_rsx = 0; count = 0;
                        pk_cpu = pk_rsx = -1;
                    }
                    count++;
                    sum_cpu += c; sum_rsx += r;
                    if (pk_cpu < 0 || c > pk_cpu) pk_cpu = (int)c;
                    if (pk_rsx < 0 || r > pk_rsx) pk_rsx = (int)r;
                    if (ts > cur_end) cur_end = ts;
                }
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    if (count > 0) {
        out->found = 1;
        out->complete = complete;
        out->start_ts = cur_start;
        out->end_ts = cur_end;
        out->duration_s = (cur_end >= cur_start) ? (cur_end - cur_start) : 0;
        out->peak_cpu = pk_cpu;
        out->peak_rsx = pk_rsx;
        out->avg_cpu = (int)((sum_cpu + count / 2) / count);
        out->avg_rsx = (int)((sum_rsx + count / 2) / count);
        out->samples = count;
    }
}

/* ---------------- boot_plugins.txt editing ---------------- */

/* Length of the line starting at p, excluding the '\n' terminator
 * and one trailing '\r'. Sets *next to the start of the following
 * line (or the final NUL). */
static size_t bootcfg_line_len(const char *p, const char **next) {
    const char *nl = strchr(p, '\n');
    const char *end = nl ? nl : p + strlen(p);
    *next = nl ? nl + 1 : end;
    if (end > p && end[-1] == '\r') end--;
    return (size_t)(end - p);
}

static int bootcfg_line_matches(const char *p, const char *line,
                                size_t line_len) {
    size_t want = strlen(line);
    return line_len == want && memcmp(p, line, want) == 0;
}

int st_bootcfg_has_line(const char *text, const char *line) {
    const char *p;
    if (!text || !line || !*line) return 0;
    p = text;
    while (*p) {
        const char *next;
        size_t len = bootcfg_line_len(p, &next);
        if (bootcfg_line_matches(p, line, len)) return 1;
        p = next;
    }
    return 0;
}

int st_bootcfg_add_line(const char *text, const char *line,
                        char *out, size_t cap) {
    size_t tlen, llen, sep, need;
    if (!text || !line || !*line || !out || cap == 0) return -1;
    tlen = strlen(text);
    llen = strlen(line);
    if (st_bootcfg_has_line(text, line)) {
        if (tlen + 1 > cap) return -1;
        memcpy(out, text, tlen + 1);
        return 0;
    }
    sep = (tlen > 0 && text[tlen - 1] != '\n') ? 1 : 0;
    need = tlen + sep + llen + 1;   /* + the new line's '\n' */
    if (need + 1 > cap) return -1;
    memcpy(out, text, tlen);
    if (sep) out[tlen] = '\n';
    memcpy(out + tlen + sep, line, llen);
    out[tlen + sep + llen] = '\n';
    out[need] = 0;
    return 1;
}

int st_bootcfg_remove_line(const char *text, const char *line,
                           char *out, size_t cap) {
    const char *p;
    size_t w = 0;
    int removed = 0;
    if (!text || !line || !*line || !out || cap == 0) return -1;
    p = text;
    while (*p) {
        const char *next;
        size_t len = bootcfg_line_len(p, &next);
        size_t raw = (size_t)(next - p);   /* line + terminator */
        if (bootcfg_line_matches(p, line, len)) {
            removed = 1;                   /* drop every occurrence */
        } else {
            if (w + raw + 1 > cap) return -1;
            memcpy(out + w, p, raw);
            w += raw;
        }
        p = next;
    }
    if (w + 1 > cap) return -1;
    out[w] = 0;
    return removed ? 1 : 0;
}

/* ---------------- verified file write ---------------- */

/* Read a whole file back and byte-compare it against data[0..len).
 * 1 = the file holds exactly those bytes. Deliberately duplicated
 * in miniature from the app's reader: this module stays free of
 * app globals so the host tests link it standalone. */
static int wv_file_matches(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "rb");
    char *buf;
    long flen;
    int ok = 0;
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    flen = ftell(f);
    if (flen < 0 || (size_t)flen != len) { fclose(f); return 0; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return 0; }
    if (len == 0) { fclose(f); return 1; }
    buf = (char *)malloc(len);
    if (!buf) { fclose(f); return 0; }
    if (fread(buf, 1, len, f) == len && memcmp(buf, data, len) == 0)
        ok = 1;
    free(buf);
    fclose(f);
    return ok;
}

/* Write data[0..len) to an already-open stream with every step
 * checked. Returns 0 or the first failing step's code; captures
 * errno into *err at the failing call. */
static int wv_write_stream(FILE *out, const char *data, size_t len,
                           int step_write, int step_flush, int step_close,
                           int *err) {
    if (len > 0 && fwrite(data, 1, len, out) != len) {
        *err = errno;
        fclose(out);
        return step_write;
    }
    if (fflush(out) != 0) {
        *err = errno;
        fclose(out);
        return step_flush;
    }
    if (fclose(out) != 0) {
        *err = errno;
        return step_close;
    }
    return 0;
}

int st_write_verified(const char *path, const char *data, size_t len,
                      int *errno_out) {
    char tmp[512];
    FILE *out;
    int err = 0, rc;
    if (errno_out) *errno_out = 0;
    if (!path || (!data && len > 0)) return ST_WV_PATH;
    if (strlen(path) + 5 > sizeof(tmp)) return ST_WV_PATH;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);

    /* Stage the exact bytes in a sibling temp file and prove them
     * by readback BEFORE the destination is touched. */
    out = fopen(tmp, "wb");
    if (!out) {
        if (errno_out) *errno_out = errno;
        return ST_WV_TMP_OPEN;
    }
    rc = wv_write_stream(out, data, len,
                         ST_WV_TMP_WRITE, ST_WV_TMP_WRITE, ST_WV_TMP_CLOSE,
                         &err);
    if (rc != 0) {
        if (errno_out) *errno_out = err;
        remove(tmp);
        return rc;
    }
    if (!wv_file_matches(tmp, data, len)) {
        remove(tmp);
        return ST_WV_TMP_VERIFY;
    }

    /* Write the destination directly. (v1.01 renamed the temp over
     * the destination here; lv2 rename() will not replace an
     * existing file, so the edit failed whenever the target
     * already existed - i.e. always, for boot_plugins.txt.) */
    out = fopen(path, "wb");
    if (!out) {
        if (errno_out) *errno_out = errno;
        remove(tmp);
        return ST_WV_OPEN;
    }
    rc = wv_write_stream(out, data, len,
                         ST_WV_WRITE, ST_WV_FLUSH, ST_WV_CLOSE, &err);
    if (rc != 0) {
        if (errno_out) *errno_out = err;
        remove(tmp);
        return rc;
    }
    remove(tmp);
    if (!wv_file_matches(path, data, len)) return ST_WV_VERIFY;
    return ST_WV_OK;
}

const char *st_wv_step_name(int rc) {
    switch (rc) {
    case ST_WV_OK:         return "ok";
    case ST_WV_PATH:       return "bad-path";
    case ST_WV_TMP_OPEN:   return "tmp-open";
    case ST_WV_TMP_WRITE:  return "tmp-write";
    case ST_WV_TMP_CLOSE:  return "tmp-close";
    case ST_WV_TMP_VERIFY: return "tmp-verify";
    case ST_WV_OPEN:       return "open";
    case ST_WV_WRITE:      return "write";
    case ST_WV_FLUSH:      return "flush";
    case ST_WV_CLOSE:      return "close";
    case ST_WV_VERIFY:     return "verify";
    default:               return "unknown";
    }
}

/* ---------------- HDD speed ---------------- */

uint32_t st_speed_x100(uint64_t bytes, uint64_t elapsed_ms) {
    long double v;
    if (bytes == 0 || elapsed_ms == 0) return 0;
    v = (long double)bytes * 100000.0L / (long double)elapsed_ms / 1048576.0L;
    if (v > 4294967295.0L) return 4294967295u;
    return (uint32_t)(v + 0.5L);
}

void st_fmt_speed(uint32_t speed_x100, char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    snprintf(buf, cap, "%lu.%02lu MB/s",
             (unsigned long)(speed_x100 / 100),
             (unsigned long)(speed_x100 % 100));
}

/* ---------------- system check ---------------- */

const char *st_chk_name(StChkStatus s) {
    switch (s) {
    case ST_CHK_OK: return "OK";
    case ST_CHK_INFO: return "INFO";
    case ST_CHK_WARN: return "WARN";
    default: return "n/a";
    }
}

StChkStatus st_chk_temps(int cpu_c, int rsx_c) {
    if (cpu_c < 0 || rsx_c < 0) return ST_CHK_NA;
    if (cpu_c >= ST_TEMP_WARN_C || rsx_c >= ST_TEMP_WARN_C) return ST_CHK_WARN;
    return ST_CHK_OK;
}

StChkStatus st_chk_fan(int fan_pct, int policy_known) {
    if (fan_pct < 0) return ST_CHK_NA;
    (void)policy_known;
    return ST_CHK_OK;   /* a live, changing speed reading = fan responding */
}

StChkStatus st_chk_hdd_space(uint64_t free_b, uint64_t total_b, int known) {
    if (!known || total_b == 0) return ST_CHK_NA;
    /* WARN at or below 10% free, per the health-check brief */
    if (free_b * 10 <= total_b) return ST_CHK_WARN;
    return ST_CHK_OK;
}

StChkStatus st_chk_hdd_speed(uint32_t read_x100, uint32_t write_x100, int measured) {
    if (!measured) return ST_CHK_NA;
    (void)read_x100; (void)write_x100;
    return ST_CHK_INFO;  /* speeds are reported, not graded: no honest threshold */
}

StChkStatus st_chk_firmware(int identified) {
    return identified ? ST_CHK_INFO : ST_CHK_NA;
}

StChkStatus st_chk_overclock(const StOcInfo *oc) {
    if (!oc || !oc->present) return ST_CHK_INFO;  /* stock clocks: fine, informational */
    if (!oc->parsed) return ST_CHK_WARN;          /* file exists but unreadable values */
    return ST_CHK_INFO;
}

StChkStatus st_chk_network(int has_ip) {
    if (has_ip < 0) return ST_CHK_NA;
    return has_ip ? ST_CHK_OK : ST_CHK_WARN;
}

StChkStatus st_chk_memory(int known) {
    return known ? ST_CHK_INFO : ST_CHK_NA;
}
