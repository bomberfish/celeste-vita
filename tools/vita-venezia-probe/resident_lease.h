/* Portable ownership bookkeeping for a future resident provider.
 * The native caller must serialize access and establish resource quiescence. */
#ifndef VNZ_RESIDENT_LEASE_H
#define VNZ_RESIDENT_LEASE_H

#include <stdint.h>

typedef enum {
    VNZ_LEASE_FREE,
    VNZ_LEASE_BOUND,
    VNZ_LEASE_ORPHANED
} VnzLeasePhase;

typedef struct {
    uint64_t generation;
    uint64_t nonce;
    uint32_t owner;
    VnzLeasePhase phase;
} VnzResidentLease;

enum {
    VNZ_LEASE_OK = 0,
    VNZ_LEASE_CACHED = 1,
    VNZ_LEASE_INVALID = -1,
    VNZ_LEASE_BUSY = -2,
    VNZ_LEASE_STALE = -3,
    VNZ_LEASE_RECOVERY_REQUIRED = -4,
    VNZ_LEASE_EXHAUSTED = -5
};

/* Query generation before attach. A repeated attach returns its original
 * generation; a stale attach cannot silently acquire a fresh session. */
int vnz_lease_attach(VnzResidentLease *lease, uint32_t owner, uint64_t observed_generation,
                     uint64_t nonce, int quiescent, uint64_t *generation);
int vnz_lease_check(const VnzResidentLease *lease, uint32_t owner, uint64_t generation);
int vnz_lease_detach(VnzResidentLease *lease, uint32_t owner, uint64_t generation, int quiescent);
void vnz_lease_owner_exit(VnzResidentLease *lease, uint32_t owner, int quiescent);

#endif
