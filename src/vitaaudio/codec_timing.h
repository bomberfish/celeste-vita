/* Private timing counters. Dump/reset only after all audio callbacks join. */
#ifndef CODEC_TIMING_H
#define CODEC_TIMING_H

#include <stdint.h>
#include <stdio.h>

typedef enum {
    CODEC_TIME_READ,
    CODEC_TIME_SOURCE,
    CODEC_TIME_OPEN,
    CODEC_TIME_FIRST_FILL,
    CODEC_TIME_LATER_FILL,
    CODEC_TIME_NATIVE_READ,
    CODEC_TIME_REPLACEMENT_READ,
    CODEC_TIME_NATIVE_FILE,
    CODEC_TIME_CLONE_FILE,
    CODEC_TIME_FILE_GATE,
    CODEC_TIME_NATIVE_SUPPORTED,
    CODEC_TIME_NATIVE_OTHER,
    CODEC_TIME_METRICS
} CodecTimeMetric;

typedef enum {
    CODEC_TIME_BEFORE_CAPTURE,
    CODEC_TIME_CAPTURE,
    CODEC_TIME_AFTER_CAPTURE,
    CODEC_TIME_CROSSING,
    CODEC_TIME_PHASES
} CodecTimePhase;

void codec_timing_reset(void);
unsigned codec_timing_phase(void);
void codec_timing_advance(CodecTimePhase phase);
void codec_timing_record(CodecTimeMetric metric, unsigned began_in, uint64_t elapsed_us);
void codec_timing_dump(FILE *log);

#endif
