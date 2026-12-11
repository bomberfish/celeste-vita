#ifndef VV_VITA_WORKER_H
#define VV_VITA_WORKER_H

#include "engine.h"

/* The image and logger belong to the resident module, not its launching app.
 * Stop succeeds only after the worker is idle and its engine is quiescent.
 * Start: zero means ready; negative means safely failed; positive means retain
 * the module for recovery because an OS resource could not be torn down. */
int vv_vita_worker_start(const void *image, size_t bytes, vv_vita_engine_log logger);
int vv_vita_worker_stop(void);

#endif
