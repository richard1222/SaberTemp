#ifndef ST_SENSORS_H
#define ST_SENSORS_H
/* PS3-side sensor/system reads. Every function returns 0 on success
 * and nonzero on failure; on failure the output is untouched so the
 * UI can print "n/a" instead of inventing a value. */
#include <stdint.h>

/* Network stack bring-up: netInitialize() THEN netCtlInit(), in
 * that order (see sensors.c - the order is load-bearing; getting
 * it wrong hard-froze the console at startup in v1.00). Safe to
 * call repeatedly; only the first call does anything. Returns 0
 * when the stack is up. */
int st_net_init(void);

/* CPU (CELL) and RSX temperatures in whole degrees C.
 * Implementation mined from Rich's local IRISMAN sources. */
int st_sensors_temps(int *cpu_c, int *rsx_c);

/* Fan: current speed percent (0-100) and policy description.
 * policy_out receives a short static string ("SYSCON", "Dynamic",
 * "Manual", "webMAN", ...) when the policy is readable, else NULL.
 * Either output may be NULL if the caller only wants the other. */
int st_sensors_fan(int *speed_pct, const char **policy_out);

/* HDD space for /dev_hdd0. */
int st_sensors_hdd(uint64_t *free_b, uint64_t *total_b);

/* Firmware: fills buf with e.g. "4.93" and cfw with the CFW name
 * when identifiable (e.g. "Evilnat 4.93 PEX Cobra 8.5" parts), else
 * empty strings. Returns 0 if at least the version was read. */
int st_sensors_firmware(char *ver, int ver_cap, char *cfw, int cfw_cap);

/* Seconds since console boot (lv2 uptime counter). */
int st_sensors_uptime(uint64_t *secs);

/* Current IPv4 address as dotted text, "" when no network. */
int st_sensors_ip(char *buf, int cap);

/* Current display resolution text, e.g. "1920x1080" / "1280x720". */
int st_sensors_resolution(char *buf, int cap);

/* Main memory: total and available bytes (sys_memory info). */
int st_sensors_memory(uint64_t *total_b, uint64_t *avail_b);

#endif
