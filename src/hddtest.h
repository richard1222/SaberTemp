#ifndef ST_HDDTEST_H
#define ST_HDDTEST_H
/* Chunked HDD speed test, driven slice by slice from the main loop
 * so the UI stays alive and Circle can cancel between chunks.
 * The temp file lives ONLY inside the app's USRDIR (path passed in)
 * and is removed on every exit path: finish, abort, or error. */
#include <stdint.h>

typedef enum { ST_HDD_WRITE = 0, ST_HDD_READ = 1 } StHddPhase;

typedef struct StHddTest StHddTest;

/* Begin a phase against path. For WRITE the file is created/truncated
 * at total_bytes. For READ the file must already exist at total_bytes
 * (the write phase's output). Returns NULL on failure. */
StHddTest *st_hddtest_begin(const char *path, uint64_t total_bytes,
                            StHddPhase phase);
/* Run one chunk (a few MB). Returns 1 while more remain, 0 when the
 * phase is complete, -1 on I/O or verify error. */
int st_hddtest_step(StHddTest *t);
uint64_t st_hddtest_done_bytes(const StHddTest *t);
uint64_t st_hddtest_total_bytes(const StHddTest *t);
/* Speed over the chunks actually run, x100 fixed point. Valid after
 * completion; also meaningful mid-run. */
uint32_t st_hddtest_speed_x100(const StHddTest *t);
/* End the phase and close the file. keep=1 leaves the file in place
 * (write phase feeding the read phase); keep=0 deletes it. */
void st_hddtest_end(StHddTest *t, int keep);
/* Abort: close and ALWAYS delete the temp file. */
void st_hddtest_abort(StHddTest *t);

#endif
