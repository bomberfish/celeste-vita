#ifndef VNZ_PROBE_MAILBOX_CLIENT_H
#define VNZ_PROBE_MAILBOX_CLIENT_H

#include "vnz_vorbis_jobs.h"
#include <stdio.h>

/* Isolated test transport. Start and stop on the owner thread; serialize jobs.
 * A pending kernel operation retains the process and its allocation for reboot. */
int vnz_probe_mailbox_start(FILE *log);
int vnz_probe_mailbox_job(const void *request, size_t bytes, int16_t *pcm,
                          size_t pcm_bytes, vv_job_reply *reply);
int vnz_probe_mailbox_stop(void);

#endif
