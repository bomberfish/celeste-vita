/* Single outstanding request for the isolated user/kernel transport probe.
 * Each side owns a separate cache line; neither side frees a pending request. */
#ifndef VNZ_PROBE_MAILBOX_H
#define VNZ_PROBE_MAILBOX_H

#include "vnz_vorbis_jobs.h"
#include <stddef.h>
#include <stdint.h>

#define VNZ_MAILBOX_OFFSET 0x210000u
#define VNZ_MAILBOX_MAGIC 0x564d4231u

typedef struct {
    volatile uint32_t magic, sequence, bytes, stop;
    uint32_t padding[60];
    struct {
        volatile uint32_t ready, sequence;
        int32_t status;
        vv_job_reply reply;
        uint32_t padding[55];
    } response;
} VnzProbeMailbox;

_Static_assert(offsetof(VnzProbeMailbox, response) == 256, "mailbox cache ownership");
_Static_assert(sizeof(VnzProbeMailbox) == 512, "mailbox size");

static inline void vnz_mailbox_barrier(void)
{
    __asm__ volatile("dmb ish" ::: "memory");
}

#endif
