#include "codec_admission.h"
#include <string.h>

int codec_admission_init(CodecAdmission *admission, unsigned media_limit)
{
    if (!admission || !media_limit || media_limit > CODEC_ADMISSION_SLOTS)
        return -1;
    memset(admission, 0, sizeof(*admission));
    admission->media_limit = media_limit;
    return 0;
}

CodecBackend codec_admission_lookup(const CodecAdmission *admission, uintptr_t owner)
{
    if (!admission || !owner)
        return CODEC_BACKEND_UNKNOWN;
    for (unsigned i = 0; i < CODEC_ADMISSION_SLOTS; ++i) {
        if (admission->entries[i].owner == owner)
            return admission->entries[i].backend;
    }
    return CODEC_BACKEND_UNKNOWN;
}

CodecBackend codec_admission_choose(CodecAdmission *admission, uintptr_t owner,
                                    int eligible)
{
    if (!admission || !owner || !admission->media_limit)
        return CODEC_BACKEND_UNKNOWN;
    CodecAdmissionEntry *vacant = NULL;
    for (unsigned i = 0; i < CODEC_ADMISSION_SLOTS; ++i) {
        CodecAdmissionEntry *entry = &admission->entries[i];
        if (entry->owner == owner)
            return entry->backend;
        if (!entry->owner && !vacant)
            vacant = entry;
    }
    if (!vacant) {
        /* An untracked native decoder may already have advanced. Keep future
         * admissions native for this session even if a slot becomes free. */
        admission->overflowed = 1;
        return CODEC_BACKEND_NATIVE;
    }
    vacant->owner = owner;
    /* Eligibility is consulted once. Native state may already have advanced. */
    if (eligible && !admission->overflowed &&
        admission->media_live < admission->media_limit) {
        vacant->backend = CODEC_BACKEND_MEDIA;
        if (++admission->media_live > admission->media_peak)
            admission->media_peak = admission->media_live;
    } else {
        vacant->backend = CODEC_BACKEND_NATIVE;
        if (++admission->native_live > admission->native_peak)
            admission->native_peak = admission->native_live;
    }
    return vacant->backend;
}

CodecBackend codec_admission_release(CodecAdmission *admission, uintptr_t owner)
{
    if (!admission || !owner)
        return CODEC_BACKEND_UNKNOWN;
    for (unsigned i = 0; i < CODEC_ADMISSION_SLOTS; ++i) {
        CodecAdmissionEntry *entry = &admission->entries[i];
        if (entry->owner != owner)
            continue;
        CodecBackend backend = entry->backend;
        if (backend == CODEC_BACKEND_MEDIA)
            --admission->media_live;
        else
            --admission->native_live;
        memset(entry, 0, sizeof(*entry));
        return backend;
    }
    /* Overflow sources are deliberately not counted as tracked live owners. */
    return admission->overflowed ? CODEC_BACKEND_NATIVE : CODEC_BACKEND_UNKNOWN;
}
