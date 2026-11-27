#include "vitals.h"
#include <stdio.h>
#include <string.h>

static int failures, checks;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_STR(got, want) do { checks++; if (strcmp((got), (want)) != 0) { \
    failures++; printf("FAIL %s:%d: got \"%s\" want \"%s\"\n", \
    __FILE__, __LINE__, (got), (want)); } } while (0)

static void test_oc(void) {
    StOcInfo oc;
    CHECK(st_oc_parse("600\n750\n", &oc) == 1);
    CHECK(oc.present == 1 && oc.parsed == 1);
    CHECK(oc.core_mhz == 600 && oc.mem_mhz == 750);
    CHECK(st_oc_parse("600\r\n750\r\n", &oc) == 1);      /* CRLF */
    CHECK(oc.core_mhz == 600 && oc.mem_mhz == 750);
    CHECK(st_oc_parse("\n  550 \n 700 \n", &oc) == 1);   /* blank lines + spaces */
    CHECK(oc.core_mhz == 550 && oc.mem_mhz == 700);
    CHECK(st_oc_parse("600 750", &oc) == 1);             /* same line */
    CHECK(st_oc_parse("", &oc) == 0);                    /* blank file */
    CHECK(oc.present == 1 && oc.parsed == 0);
    CHECK(st_oc_parse("garbage\n", &oc) == 0);           /* garbage */
    CHECK(oc.parsed == 0);
    CHECK(st_oc_parse("600\n", &oc) == 0);               /* single value */
    CHECK(st_oc_parse("600\nabc\n", &oc) == 0);          /* second garbage */
    CHECK(st_oc_parse("99999\n750\n", &oc) == 0);        /* implausible */
    CHECK(st_oc_parse(NULL, &oc) == 0);                  /* missing file body */
    CHECK(oc.present == 0);
}

static void test_fmt(void) {
    char b[64];
    CHECK(st_temp_f(0) == 32);
    CHECK(st_temp_f(100) == 212);
    CHECK(st_temp_f(48) == 118);
    CHECK(st_temp_f(52) == 126);
    CHECK(st_temp_f(-40) == -40);
    st_fmt_bytes(0, b, sizeof(b));            CHECK_STR(b, "0 B");
    st_fmt_bytes(512, b, sizeof(b));          CHECK_STR(b, "512 B");
    st_fmt_bytes(2048, b, sizeof(b));         CHECK_STR(b, "2.0 KB");
    st_fmt_bytes(1536, b, sizeof(b));         CHECK_STR(b, "1.5 KB");
    st_fmt_bytes(500ull * 1024 * 1024, b, sizeof(b)); CHECK_STR(b, "500.0 MB");
    st_fmt_bytes(465ull * 1024 * 1024 * 1024, b, sizeof(b)); CHECK_STR(b, "465.0 GB");
    st_fmt_uptime(0, b, sizeof(b));           CHECK_STR(b, "00:00:00");
    st_fmt_uptime(3661, b, sizeof(b));        CHECK_STR(b, "01:01:01");
    st_fmt_uptime(90061, b, sizeof(b));       CHECK_STR(b, "1d 01:01:01");
    st_fmt_uptime(172800 + 3600, b, sizeof(b)); CHECK_STR(b, "2d 01:00:00");
    st_fmt_hms(0, b, sizeof(b));              CHECK_STR(b, "0:00");
    st_fmt_hms(65, b, sizeof(b));             CHECK_STR(b, "1:05");
    st_fmt_hms(599, b, sizeof(b));            CHECK_STR(b, "9:59");
    st_fmt_hms(3600, b, sizeof(b));           CHECK_STR(b, "1:00:00");
    st_fmt_hms(1800, b, sizeof(b));           CHECK_STR(b, "30:00");
}

static void test_stress(void) {
    StStressTrack t;
    int i;
    st_stress_init(&t);
    CHECK(t.peak_cpu == -1 && t.peak_rsx == -1 && t.peak_fan == -1);
    CHECK(st_stress_feed(&t, 1, 50, 1, 55, 30) == ST_FEED_OK);
    CHECK(t.peak_cpu == 50 && t.peak_rsx == 55 && t.peak_fan == 30);
    CHECK(st_stress_feed(&t, 1, 48, 1, 60, 35) == ST_FEED_OK);
    CHECK(t.peak_cpu == 50 && t.peak_rsx == 60);      /* peaks hold */
    CHECK(t.warn == 0);
    CHECK(st_stress_feed(&t, 1, 79, 1, 79, 40) == ST_FEED_OK);
    CHECK(t.warn == 0);                              /* 79 < warn */
    CHECK(st_stress_feed(&t, 1, 80, 1, 70, 40) == ST_FEED_OK);
    CHECK(t.warn == 1);                              /* warn latches at 80 */
    CHECK(st_stress_feed(&t, 1, 60, 1, 85, 50) == ST_FEED_ABORT_TEMP);
    /* sensor failures: peaks frozen, streak counts, abort at limit */
    st_stress_init(&t);
    CHECK(st_stress_feed(&t, 1, 50, 1, 55, 30) == ST_FEED_OK);
    for (i = 0; i < ST_SENSOR_FAIL_LIMIT - 1; i++)
        CHECK(st_stress_feed(&t, 0, 0, 1, 55, 30) == ST_FEED_OK);
    CHECK(t.peak_cpu == 50);                         /* no bogus peak */
    CHECK(st_stress_feed(&t, 0, 0, 0, 0, -1) == ST_FEED_ABORT_SENSOR);
    /* a good read resets the streak */
    st_stress_init(&t);
    for (i = 0; i < ST_SENSOR_FAIL_LIMIT - 1; i++)
        (void)st_stress_feed(&t, 0, 0, 0, 0, -1);
    CHECK(st_stress_feed(&t, 1, 50, 1, 55, 30) == ST_FEED_OK);
    for (i = 0; i < ST_SENSOR_FAIL_LIMIT - 1; i++)
        CHECK(st_stress_feed(&t, 1, 50, 0, 0, -1) == ST_FEED_OK);
    CHECK(st_stress_feed(&t, 0, 0, 0, 0, -1) == ST_FEED_ABORT_SENSOR);
    /* duration math */
    CHECK(st_elapsed(100, 100) == 0);
    CHECK(st_elapsed(100, 160) == 60);
    CHECK(st_elapsed(100, 50) == 0);                 /* clock step back */
    CHECK(st_time_done(0, 299, 300) == 0);
    CHECK(st_time_done(0, 300, 300) == 1);
    CHECK(st_time_done(1000, 1000 + 1800, 1800) == 1);
    CHECK_STR(st_verdict_name(ST_VERDICT_COMPLETED), "COMPLETED");
    CHECK_STR(st_verdict_name(ST_VERDICT_ABORT_TEMP), "ABORTED-TEMP");
    CHECK_STR(st_mode_name(ST_MODE_RSX), "RSX");
}

static void test_game(void) {
    StGameSession g;
    const char *log1 =
        "STG START 1000\n"
        "STG 1000 50 55\n"
        "STG 1010 60 65\n"
        "STG 1020 70 66\n"
        "STG END 1025\n";
    st_game_parse(log1, &g);
    CHECK(g.found == 1 && g.complete == 1);
    CHECK(g.samples == 3);
    CHECK(g.peak_cpu == 70 && g.peak_rsx == 66);
    CHECK(g.avg_cpu == 60 && g.avg_rsx == 62);
    CHECK(g.duration_s == 20);
    /* corrupt lines are skipped, not fatal */
    const char *log2 =
        "garbage line\n"
        "STG START 2000\n"
        "STG 2000 40 44\n"
        "STG notanumber x y\n"
        "STG 2010 999 44\n"
        "STG 2010 45 47\n"
        "\n"
        "STG END 2012\n";
    st_game_parse(log2, &g);
    CHECK(g.found == 1 && g.samples == 2);
    CHECK(g.peak_cpu == 45 && g.peak_rsx == 47);
    CHECK(g.duration_s == 10);
    /* the LAST session wins */
    const char *log3 =
        "STG START 100\nSTG 100 80 80\nSTG END 110\n"
        "STG START 500\nSTG 500 41 42\nSTG 510 43 44\nSTG END 515\n";
    st_game_parse(log3, &g);
    CHECK(g.samples == 2 && g.peak_cpu == 43);
    /* open session (no END): still reported, marked incomplete */
    const char *log4 = "STG START 700\nSTG 700 50 50\nSTG 760 52 54\n";
    st_game_parse(log4, &g);
    CHECK(g.found == 1 && g.complete == 0 && g.duration_s == 60);
    /* samples without markers form an implicit session */
    const char *log5 = "STG 900 50 51\nSTG 990 55 56\n";
    st_game_parse(log5, &g);
    CHECK(g.found == 1 && g.samples == 2 && g.duration_s == 90);
    /* empty / garbage-only logs find nothing */
    st_game_parse("", &g);        CHECK(g.found == 0);
    st_game_parse("hello\n", &g); CHECK(g.found == 0);
    st_game_parse(NULL, &g);      CHECK(g.found == 0);
}

static void test_bootcfg(void) {
    const char *line = "/dev_hdd0/plugins/sabertemp.sprx";
    /* Rich's real boot_plugins.txt shape: CRLF blank first line,
     * then LF-terminated paths, no trailing blank */
    const char *real =
        "\r\n"
        "/dev_hdd0/plugins/webftp_server.sprx\n"
        "/dev_hdd0/plugins/ds45pad/ds45pad_vsh.sprx\n";
    char out[512];
    /* has_line */
    CHECK(st_bootcfg_has_line(real, "/dev_hdd0/plugins/webftp_server.sprx") == 1);
    CHECK(st_bootcfg_has_line(real, line) == 0);
    CHECK(st_bootcfg_has_line("/dev_hdd0/plugins/sabertemp.sprx\r\n", line) == 1); /* CRLF */
    CHECK(st_bootcfg_has_line("/dev_hdd0/plugins/sabertemp.sprx", line) == 1);    /* no trailing NL */
    CHECK(st_bootcfg_has_line("/dev_hdd0/plugins/sabertemp.sprx.bak\n", line) == 0); /* no substring */
    CHECK(st_bootcfg_has_line("x/dev_hdd0/plugins/sabertemp.sprx\n", line) == 0);
    CHECK(st_bootcfg_has_line("", line) == 0);
    CHECK(st_bootcfg_has_line(NULL, line) == 0);
    /* add: appends after the last line, prefix byte-identical */
    CHECK(st_bootcfg_add_line(real, line, out, sizeof(out)) == 1);
    CHECK(strncmp(out, real, strlen(real)) == 0);
    CHECK_STR(out + strlen(real), "/dev_hdd0/plugins/sabertemp.sprx\n");
    CHECK(st_bootcfg_has_line(out, line) == 1);
    /* add: already present -> 0 and an unchanged copy */
    CHECK(st_bootcfg_has_line(out, "/dev_hdd0/plugins/webftp_server.sprx") == 1);
    {
        char before[512];
        strcpy(before, out);
        CHECK(st_bootcfg_add_line(out, line, out, sizeof(out)) == 0);
        CHECK_STR(out, before);
    }
    /* add: empty file, and file without trailing newline */
    CHECK(st_bootcfg_add_line("", line, out, sizeof(out)) == 1);
    CHECK_STR(out, "/dev_hdd0/plugins/sabertemp.sprx\n");
    CHECK(st_bootcfg_add_line("abc", line, out, sizeof(out)) == 1);
    CHECK_STR(out, "abc\n/dev_hdd0/plugins/sabertemp.sprx\n");
    /* add: too-small buffer -> -1 */
    CHECK(st_bootcfg_add_line(real, line, out, 16) == -1);
    CHECK(st_bootcfg_add_line(real, line, NULL, sizeof(out)) == -1);
    /* remove: drops exactly our line, the rest byte-identical */
    {
        const char *with =
            "\r\n"
            "/dev_hdd0/plugins/webftp_server.sprx\n"
            "/dev_hdd0/plugins/sabertemp.sprx\n"
            "/dev_hdd0/plugins/ds45pad/ds45pad_vsh.sprx\n";
        CHECK(st_bootcfg_remove_line(with, line, out, sizeof(out)) == 1);
        CHECK_STR(out, real);
    }
    /* remove: CRLF line and a line at EOF without newline */
    CHECK(st_bootcfg_remove_line("a\r\n/dev_hdd0/plugins/sabertemp.sprx\r\nb\n",
                                 line, out, sizeof(out)) == 1);
    CHECK_STR(out, "a\r\nb\n");
    CHECK(st_bootcfg_remove_line("a\n/dev_hdd0/plugins/sabertemp.sprx",
                                 line, out, sizeof(out)) == 1);
    CHECK_STR(out, "a\n");
    /* remove: duplicates all go */
    CHECK(st_bootcfg_remove_line("/dev_hdd0/plugins/sabertemp.sprx\n"
                                 "/dev_hdd0/plugins/sabertemp.sprx\n",
                                 line, out, sizeof(out)) == 1);
    CHECK_STR(out, "");
    /* remove: absent -> 0 and an unchanged copy */
    CHECK(st_bootcfg_remove_line(real, line, out, sizeof(out)) == 0);
    CHECK_STR(out, real);
    CHECK(st_bootcfg_remove_line(real, line, out, 8) == -1);
}

static void test_speed_chk(void) {
    char b[64];
    CHECK(st_speed_x100(0, 1000) == 0);
    CHECK(st_speed_x100(1000, 0) == 0);
    /* 100 MiB in 10 s = 10.00 MB/s */
    CHECK(st_speed_x100(100ull * 1048576, 10000) == 1000);
    /* 64 MiB in 2 s = 32.00 MB/s */
    CHECK(st_speed_x100(64ull * 1048576, 2000) == 3200);
    st_fmt_speed(1000, b, sizeof(b)); CHECK_STR(b, "10.00 MB/s");
    st_fmt_speed(5, b, sizeof(b));    CHECK_STR(b, "0.05 MB/s");

    CHECK(st_chk_temps(50, 55) == ST_CHK_OK);
    CHECK(st_chk_temps(80, 55) == ST_CHK_WARN);
    CHECK(st_chk_temps(-1, 55) == ST_CHK_NA);
    CHECK(st_chk_fan(35, 1) == ST_CHK_OK);
    CHECK(st_chk_fan(-1, 0) == ST_CHK_NA);
    CHECK(st_chk_hdd_space(50, 100, 1) == ST_CHK_OK);
    CHECK(st_chk_hdd_space(10, 100, 1) == ST_CHK_WARN);  /* exactly 10% */
    CHECK(st_chk_hdd_space(11, 100, 1) == ST_CHK_OK);
    CHECK(st_chk_hdd_space(0, 0, 0) == ST_CHK_NA);
    CHECK(st_chk_hdd_speed(1000, 900, 1) == ST_CHK_INFO);
    CHECK(st_chk_hdd_speed(0, 0, 0) == ST_CHK_NA);
    CHECK(st_chk_firmware(1) == ST_CHK_INFO);
    CHECK(st_chk_firmware(0) == ST_CHK_NA);
    {
        StOcInfo oc;
        (void)st_oc_parse("600\n750\n", &oc);
        CHECK(st_chk_overclock(&oc) == ST_CHK_INFO);
        (void)st_oc_parse("junk", &oc);
        CHECK(st_chk_overclock(&oc) == ST_CHK_WARN);
        oc.present = 0; oc.parsed = 0;
        CHECK(st_chk_overclock(&oc) == ST_CHK_INFO);  /* stock clocks */
    }
    CHECK(st_chk_network(1) == ST_CHK_OK);
    CHECK(st_chk_network(0) == ST_CHK_WARN);
    CHECK(st_chk_network(-1) == ST_CHK_NA);
    CHECK(st_chk_memory(1) == ST_CHK_INFO);
    CHECK(st_chk_memory(0) == ST_CHK_NA);
}

static long slurp(const char *path, char *buf, size_t cap) {
    FILE *f = fopen(path, "rb");
    long len;
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    len = ftell(f);
    if (len < 0 || (size_t)len + 1 > cap) { fclose(f); return -1; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }
    if (len > 0 && fread(buf, 1, (size_t)len, f) != (size_t)len) {
        fclose(f);
        return -1;
    }
    fclose(f);
    buf[len] = 0;
    return len;
}

static void test_write_verified(void) {
    const char *path = "build/test_wv_target.txt";
    /* Rich's real boot_plugins.txt, before and after the install */
    const char *v1 = "\r\n"
        "/dev_hdd0/plugins/webftp_server.sprx\n"
        "/dev_hdd0/plugins/ds45pad/ds45pad_vsh.sprx\n";
    const char *v2 = "\r\n"
        "/dev_hdd0/plugins/webftp_server.sprx\n"
        "/dev_hdd0/plugins/ds45pad/ds45pad_vsh.sprx\n"
        "/dev_hdd0/plugins/sabertemp.sprx\n";
    char buf[256];
    int err = -1;
    /* fresh write: destination does not exist yet (v1.01's backup
     * copy took this path and worked) */
    remove(path);
    CHECK(st_write_verified(path, v1, strlen(v1), &err) == 0);
    CHECK(slurp(path, buf, sizeof(buf)) == (long)strlen(v1));
    CHECK_STR(buf, v1);
    /* THE v1.01 regression: overwrite an EXISTING file. The old
     * writer renamed the temp over the destination and lv2
     * refused; the new writer must land the new bytes in place. */
    CHECK(st_write_verified(path, v2, strlen(v2), &err) == 0);
    CHECK(slurp(path, buf, sizeof(buf)) == (long)strlen(v2));
    CHECK_STR(buf, v2);
    /* restore shape: overwrite again with the shorter original */
    CHECK(st_write_verified(path, v1, strlen(v1), &err) == 0);
    CHECK(slurp(path, buf, sizeof(buf)) == (long)strlen(v1));
    CHECK_STR(buf, v1);
    /* zero-length write produces an empty file */
    CHECK(st_write_verified(path, "", 0, &err) == 0);
    CHECK(slurp(path, buf, sizeof(buf)) == 0);
    /* missing directory: clean failure at the temp-open step,
     * with the errno captured for the log/message */
    err = 0;
    CHECK(st_write_verified("build/no_such_dir_xyz/f.txt",
                            v1, strlen(v1), &err) == ST_WV_TMP_OPEN);
    CHECK(err != 0);
    /* bad arguments */
    CHECK(st_write_verified(NULL, v1, 3, &err) == ST_WV_PATH);
    CHECK(st_write_verified(path, NULL, 3, &err) == ST_WV_PATH);
    /* step names for the failure messages */
    CHECK_STR(st_wv_step_name(ST_WV_WRITE), "write");
    CHECK_STR(st_wv_step_name(ST_WV_TMP_OPEN), "tmp-open");
    CHECK_STR(st_wv_step_name(12345), "unknown");
    remove(path);
}

int main(void) {
    test_oc();
    test_fmt();
    test_stress();
    test_game();
    test_bootcfg();
    test_write_verified();
    test_speed_chk();
    printf("test_vitals: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
