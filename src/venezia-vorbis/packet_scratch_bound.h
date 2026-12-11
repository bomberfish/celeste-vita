/* Conservative localstore bound for Tremor's current packet synthesis.
 * This excludes C stack space and the already-prepared setup tables. */
#ifndef VV_PACKET_SCRATCH_BOUND_H
#define VV_PACKET_SCRATCH_BOUND_H

#include "ivorbiscodec.h"
#include "codec_internal.h"
#include <stddef.h>

static size_t vv_scratch_align(size_t bytes)
{
    return (bytes + 7) & ~(size_t) 7;
}

static size_t vv_packet_scratch_bound(const vorbis_info *info)
{
    if (!info || !info->codec_setup || info->channels < 1 || info->channels > 2)
        return 0;
    const codec_setup_info *setup = info->codec_setup;
    long block = setup->blocksizes[1];
    if (block < 64 || block > 8192 || (block & (block - 1)))
        return 0;
    for (int i = 0; i < setup->maps; ++i) {
        if (setup->map_type[i] != 0)
            return 0;
    }
    for (int i = 0; i < setup->floors; ++i) {
        if (setup->floor_type[i] < 0 || setup->floor_type[i] > 1)
            return 0;
    }
    for (int i = 0; i < setup->residues; ++i) {
        if (setup->residue_type[i] < 0 || setup->residue_type[i] > 2)
            return 0;
    }

    size_t channels = (size_t) info->channels;
    size_t pcm = channels * vv_scratch_align((size_t) block * sizeof(ogg_int32_t));
    /* Floor 0 has at most 255 coefficients plus amplitude. Floor 1 needs
     * fewer entries. Mapping 0 calls one floor per channel. */
    size_t floors = channels * vv_scratch_align(256 * sizeof(ogg_int32_t));
    /* A partition word covers at least one residue sample. The sum across
     * submaps is at most half a block per channel, including residue 2. */
    size_t residue = channels * vv_scratch_align((size_t) block / 2 * sizeof(void *));
    return vv_scratch_align(channels * sizeof(void *)) + pcm + floors + residue;
}

#endif
