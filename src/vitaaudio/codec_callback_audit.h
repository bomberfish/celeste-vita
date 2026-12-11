/* Bounded callback timestamps; write the report only after callbacks join. */
#ifndef CODEC_CALLBACK_AUDIT_H
#define CODEC_CALLBACK_AUDIT_H

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>

#define CALLBACK_STALL_SLOTS 1024u
#define CALLBACK_STALL_US 10000u

typedef struct {
    uint64_t begin_us, end_us;
    uintptr_t owner;
    unsigned backend, eligible, requested, received;
    int result;
} CallbackStall;

#ifdef CV_AUDIO_CAPTURE
static CallbackStall callback_stalls[CALLBACK_STALL_SLOTS];
static _Atomic unsigned callback_stall_count;

static void callback_audit_record(uintptr_t owner, unsigned backend, int eligible,
                                  unsigned requested, unsigned received, int result,
                                  uint64_t begin_us, uint64_t end_us, int capturing)
{
    if (!capturing || end_us < begin_us || end_us - begin_us < CALLBACK_STALL_US)
        return;
    unsigned slot = atomic_fetch_add_explicit(&callback_stall_count, 1, memory_order_relaxed);
    if (slot >= CALLBACK_STALL_SLOTS)
        return;
    callback_stalls[slot] = (CallbackStall) {
        .begin_us = begin_us, .end_us = end_us, .owner = owner,
        .backend = backend, .eligible = eligible != 0,
        .requested = requested, .received = received, .result = result
    };
}

static void callback_audit_dump(FILE *log)
{
    unsigned seen = atomic_load_explicit(&callback_stall_count, memory_order_relaxed);
    unsigned retained = seen < CALLBACK_STALL_SLOTS ? seen : CALLBACK_STALL_SLOTS;
    fprintf(log, "CODEC CALLBACK STALLS seen=%u retained=%u capacity=%u threshold_us=%u\n",
            seen, retained, CALLBACK_STALL_SLOTS, CALLBACK_STALL_US);
    for (unsigned i = 0; i < retained; ++i) {
        const CallbackStall *stall = &callback_stalls[i];
        fprintf(log, "CODEC CALLBACK STALL index=%u begin_us=%llu end_us=%llu owner=%llx "
                "backend=%u eligible=%u requested=%u received=%u result=%d\n",
                i, (unsigned long long) stall->begin_us, (unsigned long long) stall->end_us,
                (unsigned long long) stall->owner, stall->backend, stall->eligible,
                stall->requested, stall->received, stall->result);
    }
}

#else
static void callback_audit_record(uintptr_t owner, unsigned backend, int eligible,
                                  unsigned requested, unsigned received, int result,
                                  uint64_t begin_us, uint64_t end_us, int capturing)
{
    (void) owner; (void) backend; (void) eligible; (void) requested;
    (void) received; (void) result; (void) begin_us; (void) end_us; (void) capturing;
}
static void callback_audit_dump(FILE *log) { (void) log; }
#endif
#endif
