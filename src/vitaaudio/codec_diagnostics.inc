/* Included after CodecState; metadata snapshots are bounded and published last. */
typedef struct {
    _Atomic unsigned ready;
    unsigned stage;
    int result;
    uint32_t owner, position, requested, received;
    uint32_t state[75], wave[6];
} CodecDiagnostic;

#define DIAGNOSTIC_SLOTS 32u
static CodecDiagnostic open_diagnostics[DIAGNOSTIC_SLOTS];
static CodecDiagnostic error_diagnostics[DIAGNOSTIC_SLOTS];
static _Atomic unsigned diagnostic_opens, diagnostic_errors;

void codec_diagnostic_record(void *opaque, unsigned stage, int result,
                              uint32_t position, uint32_t requested, uint32_t received)
{
    CodecState *state = opaque;
    int opening = stage == CODEC_DIAG_OPEN;
    unsigned index = atomic_fetch_add_explicit(
        opening ? &diagnostic_opens : &diagnostic_errors, 1, memory_order_relaxed);
    if (index >= DIAGNOSTIC_SLOTS)
        return;
    CodecDiagnostic *record = opening ? &open_diagnostics[index] : &error_diagnostics[index];
    record->stage = stage;
    record->result = result;
    record->owner = (uintptr_t) state;
    record->position = position;
    record->requested = requested;
    record->received = received;
    memcpy(record->state, state, sizeof(record->state));
    if (state->waveformat)
        memcpy(record->wave, state->waveformat, sizeof(record->wave));
    atomic_store_explicit(&record->ready, 1, memory_order_release);
}

static void diagnostic_dump(FILE *log)
{
    fprintf(log, "CODEC DIAG COUNTS opens=%u errors=%u limit=%u\n",
            (unsigned) diagnostic_opens, (unsigned) diagnostic_errors, DIAGNOSTIC_SLOTS);
    for (unsigned group = 0; group < 2; ++group) {
        CodecDiagnostic *records = group ? error_diagnostics : open_diagnostics;
        for (unsigned i = 0; i < DIAGNOSTIC_SLOTS; ++i) {
            const CodecDiagnostic *record = &records[i];
            if (!atomic_load_explicit(&record->ready, memory_order_acquire))
                break;
            fprintf(log, "CODEC DIAG %s index=%u stage=%u result=%d owner=%08x "
                    "position=%u requested=%u received=%u wave=",
                    group ? "ERROR" : "OPEN", i, record->stage, record->result,
                    record->owner, record->position, record->requested, record->received);
            for (unsigned word = 0; word < 6; ++word)
                fprintf(log, "%s%08x", word ? "," : "", record->wave[word]);
            fputs(" state=", log);
            for (unsigned word = 0; word < 75; ++word)
                fprintf(log, "%s%08x", word ? "," : "", record->state[word]);
            fputc('\n', log);
        }
    }
}
