/* SaberTemp stress load engine.
 *
 * CPU load: SDL worker threads running dense integer + float math
 * on stack-local data (nothing shared but an atomic stop flag and
 * an atomic iteration counter). Four workers saturate the PPE's two
 * hardware threads even while the main thread draws the HUD.
 *
 * RSX load: there is no direct GPU API in the family stack - all
 * drawing lands on the RSX through the display stack. The heaviest
 * work available there is large textured surface traffic into RSX
 * memory at the maximum flip rate, which is what this does: several
 * full-screen scaled/blended passes of pre-generated textures per
 * presented frame. That loads the RSX memory interface and flip
 * path (the 750 MHz side of Rich's overclock) continuously.
 *
 * start/stop are strictly paired: stop sets the flag, joins every
 * worker and frees every load surface, so running tests back to
 * back cannot leak threads or memory. */
#include "stress.h"
#include <SDL.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define ST_WORKERS 4
#define ST_TEX_W 640
#define ST_TEX_H 360

static SDL_atomic_t g_stop;
static SDL_atomic_t g_iters_lo;   /* 64-bit split into two atomics */
static SDL_atomic_t g_iters_hi;
static SDL_Thread *g_threads[ST_WORKERS];
static int g_thread_count;
static StStressMode g_mode;
static int g_running;
static SDL_Surface *g_tex[3];

static void add_iters(unsigned int n) {
    unsigned int lo = (unsigned int)SDL_AtomicAdd(&g_iters_lo, (int)n);
    if (lo < n) SDL_AtomicAdd(&g_iters_hi, 1);  /* wrapped */
}

static int worker_main(void *arg) {
    /* dense mixed integer/float churn over stack-local buffers */
    volatile uint32_t sink = 0;
    uint32_t a[64], b[64];
    float f[64];
    uint32_t seed = 0x9e3779b9u ^ (uint32_t)(uintptr_t)arg * 2654435761u;
    int i;
    unsigned int local = 0;
    for (i = 0; i < 64; i++) {
        a[i] = seed + (uint32_t)i * 977u;
        b[i] = 0x85ebca6bu ^ (uint32_t)i;
        f[i] = (float)(i + 1) * 0.37f;
    }
    while (!SDL_AtomicGet(&g_stop)) {
        int round;
        for (round = 0; round < 256; round++) {
            for (i = 0; i < 64; i++) {
                a[i] = (a[i] ^ b[i]) * 1664525u + 1013904223u;
                b[i] = (b[i] >> 7) | (b[i] << 25);
                b[i] ^= a[(i + 13) & 63];
                f[i] = f[i] * 1.0009765625f + f[(i + 29) & 63] * 0.5f;
                if (f[i] > 1.0e6f) f[i] *= 0.5f;
            }
        }
        local += 256u * 64u;
        if (local >= 1048576u) { add_iters(local); local = 0; }
    }
    sink = a[0] ^ b[0] ^ (uint32_t)f[0];
    (void)sink;
    if (local) add_iters(local);
    return 0;
}

static SDL_Surface *make_texture(int kind) {
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, ST_TEX_W, ST_TEX_H,
                                                    32, SDL_PIXELFORMAT_ARGB8888);
    int x, y;
    if (!s) return NULL;
    for (y = 0; y < ST_TEX_H; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)s->pixels + y * s->pitch);
        for (x = 0; x < ST_TEX_W; x++) {
            uint32_t v;
            if (kind == 0)      /* xor pattern */
                v = (uint32_t)(x ^ y) * 2654435761u;
            else if (kind == 1) /* plasma-ish bands */
                v = (uint32_t)((x * x + y * y) ^ (x * 31 + y * 17));
            else                /* checker + gradient */
                v = (((x >> 5) ^ (y >> 5)) & 1) ? 0x00c0ffeeu : (uint32_t)(x + y);
            row[x] = 0xff000000u | (v & 0x00ffffffu);
        }
    }
    return s;
}

int st_stress_start(StStressMode mode) {
    int i;
    if (g_running) st_stress_stop();
    g_mode = mode;
    SDL_AtomicSet(&g_stop, 0);
    SDL_AtomicSet(&g_iters_lo, 0);
    SDL_AtomicSet(&g_iters_hi, 0);
    g_thread_count = 0;
    for (i = 0; i < 3; i++) g_tex[i] = NULL;

    if (mode == ST_MODE_RSX || mode == ST_MODE_COMBINED) {
        for (i = 0; i < 3; i++) {
            g_tex[i] = make_texture(i);
            if (!g_tex[i]) { st_stress_stop(); return -1; }
            SDL_SetSurfaceBlendMode(g_tex[i], SDL_BLENDMODE_BLEND);
        }
    }
    if (mode == ST_MODE_CPU || mode == ST_MODE_COMBINED) {
        for (i = 0; i < ST_WORKERS; i++) {
            g_threads[i] = SDL_CreateThread(worker_main, "st_cpu",
                                            (void *)(uintptr_t)(i + 1));
            if (!g_threads[i]) { st_stress_stop(); return -1; }
            g_thread_count++;
        }
    }
    g_running = 1;
    return 0;
}

void st_stress_stop(void) {
    int i;
    SDL_AtomicSet(&g_stop, 1);
    for (i = 0; i < g_thread_count; i++) {
        if (g_threads[i]) SDL_WaitThread(g_threads[i], NULL);
        g_threads[i] = NULL;
    }
    g_thread_count = 0;
    for (i = 0; i < 3; i++) {
        if (g_tex[i]) SDL_FreeSurface(g_tex[i]);
        g_tex[i] = NULL;
    }
    g_running = 0;
}

int st_stress_running(void) { return g_running; }

void st_stress_gpu_frame(SDL_Surface *canvas) {
    SDL_Rect full = { 0, 0, 1280, 720 };
    int pass;
    static unsigned int frame_no;
    if (!g_running) return;
    if (g_mode != ST_MODE_RSX && g_mode != ST_MODE_COMBINED) return;
    if (!canvas || !g_tex[0]) return;
    frame_no++;
    /* several full-screen passes: scaled texture traffic + blends */
    for (pass = 0; pass < 4; pass++) {
        SDL_Surface *t = g_tex[(frame_no + pass) % 3];
        SDL_Rect src = { (int)((frame_no * 3 + pass * 37) % 160), 0,
                         ST_TEX_W - 160, ST_TEX_H };
        SDL_SetSurfaceAlphaMod(t, pass == 3 ? 160 : 255);
        if (pass % 2)
            SDL_BlitScaled(t, &src, canvas, &full);
        else
            SDL_BlitScaled(t, NULL, canvas, &full);
    }
    /* plus a full-screen translucent wash to force blend reads */
    {
        SDL_Surface *t = g_tex[frame_no % 3];
        SDL_SetSurfaceAlphaMod(t, 96);
        SDL_BlitScaled(t, NULL, canvas, &full);
        SDL_SetSurfaceAlphaMod(t, 255);
    }
}

unsigned long long st_stress_iterations(void) {
    unsigned int lo = (unsigned int)SDL_AtomicGet(&g_iters_lo);
    unsigned int hi = (unsigned int)SDL_AtomicGet(&g_iters_hi);
    return ((unsigned long long)hi << 32) | lo;
}
