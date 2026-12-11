/* Classify work by the actual mixer capture interval. Calls that straddle a
 * boundary are counted separately; capture writes never count as playback. */
#include "codec_timing.h"
#include <limits.h>
#include <stdatomic.h>

#define BUCKETS 10u

static const unsigned limits[BUCKETS] = {
    100, 500, 1000, 2000, 5000, 10000, 21334, 42667, 85334, UINT_MAX
};
static const char *phase_names[] = {"before", "capture", "after", "crossing"};
static const char *metric_names[] = {
    "read", "source", "open", "first", "later", "native_read",
    "replacement_read", "native_file", "clone_file", "file_gate",
    "native_supported", "native_other"
};
_Static_assert(sizeof(metric_names) / sizeof(metric_names[0]) == CODEC_TIME_METRICS,
               "Every timing metric needs a name");

typedef struct {
    _Atomic unsigned calls, maximum_us, buckets[BUCKETS];
    _Atomic uint64_t total_us;
} Timing;

static Timing timings[CODEC_TIME_PHASES][CODEC_TIME_METRICS];
static _Atomic unsigned phase;

void codec_timing_reset(void)
{
    for (unsigned p = 0; p < CODEC_TIME_PHASES; ++p) {
        for (unsigned m = 0; m < CODEC_TIME_METRICS; ++m) {
            Timing *timing = &timings[p][m];
            atomic_store(&timing->calls, 0);
            atomic_store(&timing->maximum_us, 0);
            atomic_store(&timing->total_us, 0);
            for (unsigned b = 0; b < BUCKETS; ++b)
                atomic_store(&timing->buckets[b], 0);
        }
    }
    atomic_store(&phase, CODEC_TIME_BEFORE_CAPTURE);
}

unsigned codec_timing_phase(void)
{
    return atomic_load_explicit(&phase, memory_order_acquire);
}

void codec_timing_advance(CodecTimePhase next)
{
    unsigned previous = codec_timing_phase();
    while (next > previous && next < CODEC_TIME_CROSSING &&
           !atomic_compare_exchange_weak_explicit(&phase, &previous, next,
               memory_order_release, memory_order_relaxed))
        ;
}

void codec_timing_record(CodecTimeMetric metric, unsigned began_in, uint64_t elapsed_us)
{
    if (metric >= CODEC_TIME_METRICS || began_in >= CODEC_TIME_PHASES)
        return;
    unsigned ended_in = codec_timing_phase();
    unsigned category = began_in == ended_in ? began_in : CODEC_TIME_CROSSING;
    Timing *timing = &timings[category][metric];
    unsigned elapsed = elapsed_us > UINT_MAX ? UINT_MAX : (unsigned) elapsed_us;
    unsigned bucket = 0;
    while (elapsed > limits[bucket])
        ++bucket;
    atomic_fetch_add_explicit(&timing->calls, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&timing->buckets[bucket], 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&timing->total_us, elapsed_us, memory_order_relaxed);
    unsigned maximum = atomic_load_explicit(&timing->maximum_us, memory_order_relaxed);
    while (elapsed > maximum && !atomic_compare_exchange_weak_explicit(
               &timing->maximum_us, &maximum, elapsed, memory_order_relaxed, memory_order_relaxed))
        ;
}

void codec_timing_dump(FILE *log)
{
    fprintf(log, "CODEC TIMING limits_us=");
    for (unsigned b = 0; b < BUCKETS; ++b)
        fprintf(log, "%s%u", b ? "," : "", limits[b]);
    fprintf(log, " final_phase=%u\n", codec_timing_phase());
    for (unsigned p = 0; p < CODEC_TIME_PHASES; ++p) {
        for (unsigned m = 0; m < CODEC_TIME_METRICS; ++m) {
            const Timing *timing = &timings[p][m];
            fprintf(log, "CODEC TIMING phase=%s metric=%s calls=%u total_us=%llu max_us=%u buckets=",
                phase_names[p], metric_names[m], atomic_load(&timing->calls),
                (unsigned long long) atomic_load(&timing->total_us),
                atomic_load(&timing->maximum_us));
            for (unsigned b = 0; b < BUCKETS; ++b)
                fprintf(log, "%s%u", b ? "," : "", atomic_load(&timing->buckets[b]));
            fputc('\n', log);
        }
    }
}
