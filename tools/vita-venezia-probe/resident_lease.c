#include "resident_lease.h"

int vnz_lease_attach(VnzResidentLease *lease, uint32_t owner, uint64_t observed_generation,
                     uint64_t nonce, int quiescent, uint64_t *generation)
{
    if (!lease || !generation || !owner || !nonce)
        return VNZ_LEASE_INVALID;
    if (lease->phase == VNZ_LEASE_ORPHANED)
        return VNZ_LEASE_RECOVERY_REQUIRED;
    if (observed_generation != UINT64_MAX && lease->generation == observed_generation + 1 &&
        lease->owner == owner && lease->nonce == nonce) {
        if (lease->phase != VNZ_LEASE_BOUND)
            return VNZ_LEASE_STALE;
        *generation = lease->generation;
        return VNZ_LEASE_CACHED;
    }
    if (lease->phase == VNZ_LEASE_BOUND || !quiescent)
        return VNZ_LEASE_BUSY;
    if (observed_generation != lease->generation)
        return VNZ_LEASE_STALE;
    if (lease->generation == UINT64_MAX)
        return VNZ_LEASE_EXHAUSTED;
    ++lease->generation;
    lease->owner = owner;
    lease->nonce = nonce;
    lease->phase = VNZ_LEASE_BOUND;
    *generation = lease->generation;
    return VNZ_LEASE_OK;
}

int vnz_lease_check(const VnzResidentLease *lease, uint32_t owner, uint64_t generation)
{
    if (!lease || !owner || !generation)
        return VNZ_LEASE_INVALID;
    if (lease->phase == VNZ_LEASE_ORPHANED)
        return VNZ_LEASE_RECOVERY_REQUIRED;
    if (lease->phase != VNZ_LEASE_BOUND || lease->owner != owner || lease->generation != generation)
        return VNZ_LEASE_STALE;
    return VNZ_LEASE_OK;
}

int vnz_lease_detach(VnzResidentLease *lease, uint32_t owner, uint64_t generation, int quiescent)
{
    if (!lease || !owner || !generation)
        return VNZ_LEASE_INVALID;
    if (lease->phase == VNZ_LEASE_ORPHANED)
        return VNZ_LEASE_RECOVERY_REQUIRED;
    if (lease->owner != owner || lease->generation != generation)
        return VNZ_LEASE_STALE;
    if (lease->phase == VNZ_LEASE_FREE)
        return VNZ_LEASE_CACHED;
    if (!quiescent)
        return VNZ_LEASE_BUSY;
    lease->phase = VNZ_LEASE_FREE;
    return VNZ_LEASE_OK;
}

void vnz_lease_owner_exit(VnzResidentLease *lease, uint32_t owner, int quiescent)
{
    if (lease && lease->phase == VNZ_LEASE_BOUND && lease->owner == owner) {
        // Process death alone does not prove that media or mappings are idle.
        lease->phase = quiescent ? VNZ_LEASE_FREE : VNZ_LEASE_ORPHANED;
    }
}
