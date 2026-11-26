#include "runtime_ps3.h"
#include <SDL.h>
#include <sysutil/sysutil.h>

#define CT_CALLBACK_SLOT 0

static SDL_atomic_t exit_flag;

static void system_callback(u64 status, u64 param, void *userdata) {
    (void)param;
    (void)userdata;
    if (status == SYSUTIL_EXIT_GAME)
        SDL_AtomicSet(&exit_flag, 1);
}

int runtime_init(void) {
    SDL_AtomicSet(&exit_flag, 0);
    return sysUtilRegisterCallback(CT_CALLBACK_SLOT, system_callback, NULL) != 0;
}

int runtime_exit_requested(void) {
    return SDL_AtomicGet(&exit_flag);
}

void runtime_shutdown(void) {
    sysUtilUnregisterCallback(CT_CALLBACK_SLOT);
}
