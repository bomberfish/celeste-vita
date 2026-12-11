#include "short_state.h"
#include <limits.h>

int vnz_short_begin(VnzShortState *state, uint32_t sequence, unsigned operation)
{
    if (!sequence || state->failed)
        return VNZ_SHORT_REJECTED;
    if (sequence == state->sequence) {
        if (operation != state->operation)
            return VNZ_SHORT_REJECTED;
        return state->phase == VNZ_SHORT_DONE ? VNZ_SHORT_CACHED : 0;
    }
    if (state->sequence == UINT32_MAX || sequence != state->sequence + 1 ||
        (state->sequence && state->phase != VNZ_SHORT_DONE))
        return VNZ_SHORT_REJECTED;
    if ((operation == VNZ_SHORT_OPEN && state->open) ||
        (operation != VNZ_SHORT_OPEN && !state->open) ||
        operation < VNZ_SHORT_OPEN || operation > VNZ_SHORT_CLOSE)
        return VNZ_SHORT_REJECTED;
    state->sequence = sequence;
    state->operation = operation;
    state->phase = operation == VNZ_SHORT_OPEN ? VNZ_SHORT_VALIDATE : VNZ_SHORT_LOCK;
    return 0;
}

int vnz_short_advance(VnzShortState *state, VnzShortAction action, void *context)
{
    if (!state->sequence || state->failed)
        return VNZ_SHORT_REJECTED;
    while (state->phase != VNZ_SHORT_DONE) {
        int result = action(context, state->phase);
        if (result == VNZ_SHORT_RETRY)
            return result;
        if (result) {
            state->failed = 1;
            return result;
        }
        if (state->phase == VNZ_SHORT_UNLOCK && state->operation != VNZ_SHORT_CLOSE) {
            state->phase = VNZ_SHORT_DONE;
        } else {
            state->phase = (VnzShortPhase) (state->phase + 1);
        }
    }
    state->open = state->operation != VNZ_SHORT_CLOSE;
    return 0;
}
