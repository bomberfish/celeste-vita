/* Replay bookkeeping for the experimental bounded-call transport. */
#ifndef VNZ_SHORT_STATE_H
#define VNZ_SHORT_STATE_H

#include <stdint.h>

enum {
    VNZ_SHORT_OPEN = 4,
    VNZ_SHORT_JOB = 5,
    VNZ_SHORT_CLOSE = 6
};

typedef enum {
    VNZ_SHORT_VALIDATE,
    VNZ_SHORT_MAP,
    VNZ_SHORT_PATCH,
    VNZ_SHORT_PREPARE,
    VNZ_SHORT_SUSPEND,
    VNZ_SHORT_RESUME,
    VNZ_SHORT_LOCK,
    VNZ_SHORT_EXECUTE,
    VNZ_SHORT_UNLOCK,
    VNZ_SHORT_RESTORE,
    VNZ_SHORT_RESTORE_PREPARE,
    VNZ_SHORT_RESTORE_SUSPEND,
    VNZ_SHORT_RESTORE_RESUME,
    VNZ_SHORT_UNMAP,
    VNZ_SHORT_DONE
} VnzShortPhase;

typedef struct {
    uint32_t sequence;
    unsigned operation;
    VnzShortPhase phase;
    int open;
    int failed;
} VnzShortState;

enum {
    VNZ_SHORT_RETRY = 1,
    VNZ_SHORT_CACHED = 2,
    VNZ_SHORT_REJECTED = -1
};

/* One caller at a time. A cancelled action may return RETRY only when it has
 * performed no side effects; ambiguous hardware failures must remain fatal. */
typedef int (*VnzShortAction)(void *, VnzShortPhase);
int vnz_short_begin(VnzShortState *, uint32_t sequence, unsigned operation);
int vnz_short_advance(VnzShortState *, VnzShortAction, void *context);

#endif
