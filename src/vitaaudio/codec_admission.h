/* A codec owner keeps one decoder backend for its entire lifetime.
 * The caller serializes all operations and resets only after FMOD has stopped. */
#ifndef CODEC_ADMISSION_H
#define CODEC_ADMISSION_H

#include <stdint.h>

#define CODEC_ADMISSION_SLOTS 64u

typedef enum {
    CODEC_BACKEND_UNKNOWN = 0,
    CODEC_BACKEND_NATIVE,
    CODEC_BACKEND_MEDIA
} CodecBackend;

typedef struct {
    uintptr_t owner;
    CodecBackend backend;
} CodecAdmissionEntry;

typedef struct {
    CodecAdmissionEntry entries[CODEC_ADMISSION_SLOTS];
    unsigned media_limit, media_live, native_live;
    unsigned media_peak, native_peak, overflowed;
} CodecAdmission;

int codec_admission_init(CodecAdmission *admission, unsigned media_limit);
/* An ineligible owner stays native until release, even if its metadata changes. */
CodecBackend codec_admission_choose(CodecAdmission *admission, uintptr_t owner,
                                    int eligible);
CodecBackend codec_admission_lookup(const CodecAdmission *admission, uintptr_t owner);
CodecBackend codec_admission_release(CodecAdmission *admission, uintptr_t owner);

#endif
