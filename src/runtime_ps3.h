#ifndef CT_RUNTIME_PS3_H
#define CT_RUNTIME_PS3_H
/* Minimal sysutil runtime: registers the system callback so the
 * XMB "quit game" event is seen, and exposes the exit flag that
 * display.c polls while waiting for flips. Same contract as Neon
 * Lounge's runtime_ps3.h, without its app-specific extras. */
int runtime_init(void);
int runtime_exit_requested(void);
void runtime_shutdown(void);
#endif
