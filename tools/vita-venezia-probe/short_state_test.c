/* Inject cancellation at every phase and verify exactly-once side effects. */
#include "short_state.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    unsigned visits[VNZ_SHORT_DONE];
    unsigned completed[VNZ_SHORT_DONE];
    int cancel_phase;
    int fail_phase;
} Model;

static int perform(void *context, VnzShortPhase phase)
{
    Model *model = context;
    ++model->visits[phase];
    if ((int) phase == model->fail_phase)
        return -7;
    if ((int) phase == model->cancel_phase && model->visits[phase] == 1)
        return VNZ_SHORT_RETRY;
    ++model->completed[phase];
    return 0;
}

static void request(VnzShortState *state, Model *model, unsigned operation)
{
    unsigned sequence = state->sequence + 1;
    assert(vnz_short_begin(state, sequence, operation) == 0);
    int result = vnz_short_advance(state, perform, model);
    if (result == VNZ_SHORT_RETRY) {
        VnzShortState saved = *state;
        assert(vnz_short_begin(state, sequence + 1, operation) == VNZ_SHORT_REJECTED);
        assert(!memcmp(&saved, state, sizeof(saved)));
        assert(vnz_short_begin(state, sequence, operation) == 0);
        result = vnz_short_advance(state, perform, model);
    }
    assert(result == 0);
    Model completed = *model;
    assert(vnz_short_begin(state, sequence, operation) == VNZ_SHORT_CACHED);
    assert(vnz_short_advance(state, perform, model) == 0);
    assert(!memcmp(&completed, model, sizeof(completed)));
    for (unsigned phase = 0; phase < VNZ_SHORT_DONE; ++phase)
        assert(model->completed[phase] <= 1);
}

int main(void)
{
    for (int cancellation = -1; cancellation < VNZ_SHORT_DONE; ++cancellation) {
        VnzShortState state = {0};
        Model model = {.cancel_phase = cancellation, .fail_phase = -1};
        assert(vnz_short_begin(&state, 0, VNZ_SHORT_OPEN) == VNZ_SHORT_REJECTED);
        assert(vnz_short_begin(&state, 1, VNZ_SHORT_JOB) == VNZ_SHORT_REJECTED);
        assert(vnz_short_begin(&state, 2, VNZ_SHORT_OPEN) == VNZ_SHORT_REJECTED);
        request(&state, &model, VNZ_SHORT_OPEN);
        assert(state.open);
        for (unsigned phase = VNZ_SHORT_VALIDATE; phase <= VNZ_SHORT_UNLOCK; ++phase)
            assert(model.completed[phase] == 1);
        assert(vnz_short_begin(&state, 2, VNZ_SHORT_OPEN) == VNZ_SHORT_REJECTED);
        model = (Model) {.cancel_phase = cancellation, .fail_phase = -1};
        request(&state, &model, VNZ_SHORT_JOB);
        for (unsigned phase = VNZ_SHORT_LOCK; phase <= VNZ_SHORT_UNLOCK; ++phase)
            assert(model.completed[phase] == 1);
        assert(vnz_short_begin(&state, 1, VNZ_SHORT_OPEN) == VNZ_SHORT_REJECTED);
        assert(vnz_short_begin(&state, 2, VNZ_SHORT_CLOSE) == VNZ_SHORT_REJECTED);
        model = (Model) {.cancel_phase = cancellation, .fail_phase = -1};
        request(&state, &model, VNZ_SHORT_CLOSE);
        assert(!state.open);
        for (unsigned phase = VNZ_SHORT_LOCK; phase < VNZ_SHORT_DONE; ++phase)
            assert(model.completed[phase] == 1);
        model = (Model) {.cancel_phase = cancellation, .fail_phase = -1};
        request(&state, &model, VNZ_SHORT_OPEN);
        assert(state.open);
    }
    for (int failure = 0; failure < VNZ_SHORT_DONE; ++failure) {
        VnzShortState state = {0};
        Model model = {.cancel_phase = -1, .fail_phase = failure};
        assert(vnz_short_begin(&state, 1, VNZ_SHORT_OPEN) == 0);
        int result = vnz_short_advance(&state, perform, &model);
        if (!result) {
            assert(vnz_short_begin(&state, 2, VNZ_SHORT_CLOSE) == 0);
            result = vnz_short_advance(&state, perform, &model);
        }
        assert(result == -7 && state.failed);
        Model failed = model;
        assert(vnz_short_begin(&state, state.sequence, state.operation) == VNZ_SHORT_REJECTED);
        assert(vnz_short_advance(&state, perform, &model) == VNZ_SHORT_REJECTED);
        assert(!memcmp(&failed, &model, sizeof(failed)));
    }
    VnzShortState exhausted = {
        .sequence = UINT32_MAX, .operation = VNZ_SHORT_CLOSE, .phase = VNZ_SHORT_DONE
    };
    assert(vnz_short_begin(&exhausted, 0, VNZ_SHORT_OPEN) == VNZ_SHORT_REJECTED);
    assert(vnz_short_begin(&exhausted, 1, VNZ_SHORT_OPEN) == VNZ_SHORT_REJECTED);
    puts("short-call replay, cancellation and fatal ownership tests passed");
    return 0;
}
