#include "hddtest.h"
#include "vitals.h"
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ST_CHUNK (2u * 1024u * 1024u)   /* 2 MiB per step */

struct StHddTest {
    FILE *f;
    char path[256];
    uint64_t total;
    uint64_t done;
    uint64_t active_ms;   /* time inside chunk I/O only */
    StHddPhase phase;
    uint32_t *buf;
};

static uint32_t pattern_word(uint64_t block, uint32_t idx) {
    return (uint32_t)(block * 2654435761u) ^ 0xA5A5A5A5u ^ idx;
}

static void fill_block(uint32_t *buf, uint64_t block) {
    uint32_t i, n = ST_CHUNK / 4;
    for (i = 0; i < n; i++) buf[i] = pattern_word(block, i);
}

static int check_block(const uint32_t *buf, uint64_t block, uint64_t valid) {
    uint32_t i, n = (uint32_t)(valid / 4);
    for (i = 0; i < n; i++)
        if (buf[i] != pattern_word(block, i)) return -1;
    return 0;
}

StHddTest *st_hddtest_begin(const char *path, uint64_t total_bytes,
                            StHddPhase phase) {
    StHddTest *t = (StHddTest *)calloc(1, sizeof(*t));
    if (!t) return NULL;
    snprintf(t->path, sizeof(t->path), "%s", path);
    t->total = total_bytes;
    t->phase = phase;
    t->buf = (uint32_t *)malloc(ST_CHUNK);
    if (!t->buf) { free(t); return NULL; }
    t->f = fopen(path, phase == ST_HDD_WRITE ? "wb" : "rb");
    if (!t->f) { free(t->buf); free(t); return NULL; }
    return t;
}

int st_hddtest_step(StHddTest *t) {
    uint64_t remain, this;
    Uint32 t0, t1;   /* this SDL2 port has no SDL_GetTicks64; unsigned
                      * 32-bit subtraction is wraparound-safe here */
    if (!t || !t->f) return -1;
    if (t->done >= t->total) return 0;
    remain = t->total - t->done;
    this = remain < ST_CHUNK ? remain : ST_CHUNK;
    t0 = SDL_GetTicks();
    if (t->phase == ST_HDD_WRITE) {
        fill_block(t->buf, t->done / ST_CHUNK);
        if (fwrite(t->buf, 1, (size_t)this, t->f) != (size_t)this) return -1;
    } else {
        if (fread(t->buf, 1, (size_t)this, t->f) != (size_t)this) return -1;
        if (check_block(t->buf, t->done / ST_CHUNK, this) != 0) return -1;
    }
    t1 = SDL_GetTicks();
    t->active_ms += (t1 - t0);
    t->done += this;
    return t->done >= t->total ? 0 : 1;
}

uint64_t st_hddtest_done_bytes(const StHddTest *t) { return t ? t->done : 0; }
uint64_t st_hddtest_total_bytes(const StHddTest *t) { return t ? t->total : 0; }

uint32_t st_hddtest_speed_x100(const StHddTest *t) {
    if (!t) return 0;
    return st_speed_x100(t->done, t->active_ms);
}

void st_hddtest_end(StHddTest *t, int keep) {
    if (!t) return;
    if (t->f) {
        fflush(t->f);
        fclose(t->f);
        t->f = NULL;
    }
    if (!keep) remove(t->path);
    free(t->buf);
    free(t);
}

void st_hddtest_abort(StHddTest *t) {
    st_hddtest_end(t, 0);
}
