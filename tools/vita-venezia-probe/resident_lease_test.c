/* Interleave callers and stale requests across close, PID reuse and owner exit. */
#include "resident_lease.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    VnzResidentLease lease = {0};
    uint64_t first = 0, next = 0;
    assert(vnz_lease_attach(&lease, 10, 0, 11, 1, &first) == VNZ_LEASE_OK);
    assert(first == 1);
    VnzResidentLease saved = lease;
    assert(vnz_lease_attach(&lease, 20, 0, 22, 1, &next) == VNZ_LEASE_BUSY);
    assert(vnz_lease_attach(&lease, 10, 1, 33, 1, &next) == VNZ_LEASE_BUSY);
    assert(vnz_lease_detach(&lease, 10, first, 0) == VNZ_LEASE_BUSY);
    assert(vnz_lease_check(&lease, 20, first) == VNZ_LEASE_STALE);
    assert(!memcmp(&saved, &lease, sizeof(lease)));

    // A lost attach reply must not consume a second generation.
    assert(vnz_lease_attach(&lease, 10, 0, 11, 0, &next) == VNZ_LEASE_CACHED);
    assert(next == first && !memcmp(&saved, &lease, sizeof(lease)));
    assert(vnz_lease_detach(&lease, 10, first, 1) == VNZ_LEASE_OK);
    assert(vnz_lease_detach(&lease, 10, first, 1) == VNZ_LEASE_CACHED);
    assert(vnz_lease_attach(&lease, 10, 0, 11, 1, &next) == VNZ_LEASE_STALE);
    assert(vnz_lease_attach(&lease, 20, 0, 22, 1, &next) == VNZ_LEASE_STALE);
    assert(vnz_lease_attach(&lease, 20, 1, 22, 0, &next) == VNZ_LEASE_BUSY);
    assert(vnz_lease_attach(&lease, 20, 1, 22, 1, &next) == VNZ_LEASE_OK);
    assert(next == 2);
    saved = lease;
    assert(vnz_lease_detach(&lease, 10, first, 1) == VNZ_LEASE_STALE);
    vnz_lease_owner_exit(&lease, 10, 1);
    assert(!memcmp(&saved, &lease, sizeof(lease)));
    vnz_lease_owner_exit(&lease, 20, 1);
    assert(lease.phase == VNZ_LEASE_FREE);

    // Even if the OS later reuses a PID, old generations stay invalid.
    for (unsigned i = 0; i < 10000; ++i) {
        uint64_t observed = lease.generation;
        assert(vnz_lease_attach(&lease, 10, observed, 100 + i, 1, &next) == VNZ_LEASE_OK);
        assert(next == observed + 1);
        assert(vnz_lease_check(&lease, 10, first) == VNZ_LEASE_STALE);
        assert(vnz_lease_check(&lease, 10, next) == VNZ_LEASE_OK);
        assert(vnz_lease_detach(&lease, 10, next, 1) == VNZ_LEASE_OK);
    }
    assert(vnz_lease_attach(&lease, 10, lease.generation, 99, 1, &next) == VNZ_LEASE_OK);
    vnz_lease_owner_exit(&lease, 10, 0);
    assert(lease.phase == VNZ_LEASE_ORPHANED);
    saved = lease;
    assert(vnz_lease_attach(&lease, 20, lease.generation, 33, 1, &next) == VNZ_LEASE_RECOVERY_REQUIRED);
    assert(vnz_lease_detach(&lease, 10, next, 1) == VNZ_LEASE_RECOVERY_REQUIRED);
    vnz_lease_owner_exit(&lease, 10, 1);
    assert(!memcmp(&saved, &lease, sizeof(lease)));

    lease = (VnzResidentLease) {.generation = UINT64_MAX};
    assert(vnz_lease_attach(&lease, 10, UINT64_MAX, 1, 1, &next) == VNZ_LEASE_EXHAUSTED);
    assert(vnz_lease_attach(&lease, 10, 0, 1, 1, &next) == VNZ_LEASE_STALE);
    assert(vnz_lease_attach(&lease, 0, UINT64_MAX, 1, 1, &next) == VNZ_LEASE_INVALID);
    assert(vnz_lease_attach(&lease, 10, UINT64_MAX, 0, 1, &next) == VNZ_LEASE_INVALID);
    puts("resident lease replay, competing callers, PID reuse and orphan retention passed");
    return 0;
}
