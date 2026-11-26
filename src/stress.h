#ifndef ST_STRESS_H
#define ST_STRESS_H
/* Stress load engine. Modes:
 *  CPU      - PPE worker threads doing dense integer/FP math,
 *             rendering reduced to the test screen itself.
 *  RSX      - the main thread renders a heavy full-screen scene
 *             every frame (large textured geometry via SDL surface
 *             blits through the family's RSX display stack); no
 *             worker threads.
 *  COMBINED - both at once.
 * st_stress_start/stop are strictly paired: stop joins every worker
 * and frees every load surface, so back-to-back tests never leak. */
#include "vitals.h"

/* Start load for mode. gpu_load is engaged by the render loop calling
 * st_stress_gpu_frame() each presented frame in RSX/COMBINED modes.
 * Returns 0 on success. Safe to call when already stopped; starting
 * while running first stops the previous load completely. */
int st_stress_start(StStressMode mode);
void st_stress_stop(void);
int st_stress_running(void);

/* Render one heavy GPU-load frame onto the 1280x720 canvas (called
 * instead of the normal test-screen draw in RSX/COMBINED modes,
 * before the HUD is overlaid). No-op in CPU mode / when stopped. */
struct SDL_Surface;
void st_stress_gpu_frame(struct SDL_Surface *canvas);

/* Total worker iterations completed (liveness proof for the log). */
unsigned long long st_stress_iterations(void);

#endif
