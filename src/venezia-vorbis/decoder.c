#include "vnz_vorbis.h"
#include "vv_trace.h"
#include "ivorbiscodec.h"
#include "codec_internal.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#ifdef VV_ENABLE_PACKET_BATCH
#include "packet_batch.h"
#endif
#ifdef VV_ENABLE_IVC2_PCM
#include "pcm_ivc2.h"
#endif

struct vv_setup {
    vorbis_info info;
    unsigned references;
};

struct vv_decoder {
    vv_setup *setup;
    vorbis_dsp_state dsp;
    vorbis_block block;
    int dsp_ready;
    int block_ready;
    int ended;
    int64_t sequence;
};

void vv_decoder_destroy(vv_decoder *decoder)
{
    if (!decoder)
        return;
    if (decoder->block_ready)
        vorbis_block_clear(&decoder->block);
    if (decoder->dsp_ready)
        vorbis_dsp_clear(&decoder->dsp);
    vv_setup_release(decoder->setup);
    free(decoder);
}

void vv_setup_release(vv_setup *setup)
{
    if (setup && --setup->references == 0) {
        vorbis_info_clear(&setup->info);
        free(setup);
    }
}

int vv_setup_get_packet_modes(const vv_setup *setup, vv_packet_modes *modes)
{
    if (!setup || !modes)
        return VV_INVALID;
    const codec_setup_info *info = setup->info.codec_setup;
    if (!info || info->modes < 1 || info->modes > 64)
        return VV_INVALID;
    memset(modes, 0, sizeof(*modes));
    modes->mode_count = (uint8_t) info->modes;
    for (unsigned count = (unsigned) info->modes - 1; count; count >>= 1)
        ++modes->mode_bits;
    for (unsigned block = 0; block < 2; ++block) {
        unsigned bits = 0;
        for (unsigned size = (unsigned) info->blocksizes[block]; size > 1; size >>= 1)
            ++bits;
        modes->block_sizes |= bits << (block * 4);
    }
    for (int i = 0; i < info->modes; ++i)
        modes->block_flags[i] = (uint8_t) info->mode_param[i]->blockflag;
    return VV_OK;
}

int vv_setup_create(const uint8_t *headers[3], const uint32_t lengths[3], vv_setup **out)
{
    if (!out)
        return VV_INVALID;
    *out = NULL;
    if (!headers || !lengths)
        return VV_INVALID;
    for (int i = 0; i < 3; ++i) {
        if (!headers[i] || lengths[i] == 0 || lengths[i] > 256 * 1024)
            return VV_INVALID;
    }
    vv_setup *setup = calloc(1, sizeof(*setup));
    if (!setup)
        return VV_NOMEM;
    setup->references = 1;
    vorbis_info_init(&setup->info);
    vorbis_comment comments;
    vorbis_comment_init(&comments);
    for (int i = 0; i < 3; ++i) {
        ogg_packet packet = {0};
        packet.packet = (unsigned char *) headers[i];
        packet.bytes = lengths[i];
        packet.b_o_s = i == 0;
        packet.packetno = i;
        VV_TRACE(0x10, i);
        if (vorbis_synthesis_headerin(&setup->info, &comments, &packet))
            goto invalid;
        VV_TRACE(0x11, i);
        if (i == 0 && (setup->info.channels < 1 || setup->info.channels > 2))
            goto invalid;
    }
    /* Compile codebooks and optional shared mode lookups before publishing
     * the setup. Later decoder creation must not mutate shared tables. */
    VV_TRACE(0x12, 0);
    vorbis_dsp_state preparation = {0};
    int result = vorbis_synthesis_init(&preparation, &setup->info);
    vorbis_dsp_clear(&preparation);
    if (result)
        goto invalid;
    VV_TRACE(0x13, 0);
    vorbis_comment_clear(&comments);
    *out = setup;
    return VV_OK;

invalid:
    vorbis_comment_clear(&comments);
    vv_setup_release(setup);
    return VV_INVALID;
}

int vv_decoder_create_with_setup(vv_setup *setup, vv_decoder **out)
{
    if (!out)
        return VV_INVALID;
    *out = NULL;
    if (!setup || setup->references == UINT_MAX)
        return VV_INVALID;
    vv_decoder *decoder = calloc(1, sizeof(*decoder));
    if (!decoder)
        return VV_NOMEM;
    decoder->setup = setup;
    ++setup->references;
    if (vorbis_synthesis_init(&decoder->dsp, &setup->info))
        goto invalid;
    decoder->dsp_ready = 1;
    if (vorbis_block_init(&decoder->dsp, &decoder->block))
        goto invalid;
    decoder->block_ready = 1;
    decoder->sequence = 3;
    *out = decoder;
    return VV_OK;

invalid:
    vv_decoder_destroy(decoder);
    return VV_INVALID;
}

int vv_decoder_create(const uint8_t *headers[3], const uint32_t lengths[3],
                      vv_decoder **out)
{
    if (!out)
        return VV_INVALID;
    *out = NULL;
    vv_setup *setup = NULL;
    int result = vv_setup_create(headers, lengths, &setup);
    if (result == VV_OK)
        result = vv_decoder_create_with_setup(setup, out);
    vv_setup_release(setup);
    return result;
}

unsigned vv_decoder_channels(const vv_decoder *decoder)
{
    return decoder ? (unsigned) decoder->setup->info.channels : 0;
}

unsigned vv_decoder_rate(const vv_decoder *decoder)
{
    return decoder ? (unsigned) decoder->setup->info.rate : 0;
}

int vv_decoder_submit(vv_decoder *decoder, const uint8_t *data, uint32_t bytes,
                      int64_t granule_position, int end_of_stream)
{
    if (!decoder || !data || bytes == 0 || bytes > 65535 || decoder->ended ||
        granule_position < -1)
        return VV_INVALID;
    if (vorbis_synthesis_pcmout(&decoder->dsp, NULL) > 0)
        return VV_NEED_OUTPUT;
    ogg_packet packet = {0};
    packet.packet = (unsigned char *) data;
    packet.bytes = bytes;
    packet.packetno = decoder->sequence;
    packet.granulepos = granule_position;
    packet.e_o_s = !!end_of_stream;
    VV_TRACE(0x20, (unsigned) decoder->sequence);
    if (vorbis_synthesis(&decoder->block, &packet))
        return VV_BAD_PACKET;
    VV_TRACE(0x21, (unsigned) decoder->sequence);
    if (vorbis_synthesis_blockin(&decoder->dsp, &decoder->block))
        return VV_BAD_PACKET;
    VV_TRACE(0x22, (unsigned) decoder->sequence);
    ++decoder->sequence;
    decoder->ended = !!end_of_stream;
    return VV_OK;
}

int vv_decoder_read(vv_decoder *decoder, int16_t *output, unsigned frames)
{
    if (!decoder || (!output && frames) || frames > INT_MAX)
        return VV_INVALID;
    ogg_int32_t **pcm;
    int available = vorbis_synthesis_pcmout(&decoder->dsp, &pcm);
    if (available <= 0)
        return available;
    if ((unsigned) available > frames)
        available = frames;
    unsigned channels = decoder->setup->info.channels;
    int frame = 0;
#ifdef VV_ENABLE_IVC2_PCM
    if (channels == 2 && available >= 16 &&
        !(((uintptr_t) output | (uintptr_t) pcm[0] | (uintptr_t) pcm[1]) & 7)) {
        frame = available & ~1;
        vv_pcm16_stereo(output, pcm[0], pcm[1], (unsigned) frame);
    }
#endif
    for (; frame < available; ++frame) {
        for (unsigned channel = 0; channel < channels; ++channel) {
            int value = pcm[channel][frame] >> 9;
            if (value > 32767)
                value = 32767;
            if (value < -32768)
                value = -32768;
            output[frame * channels + channel] = value;
        }
    }
    vorbis_synthesis_read(&decoder->dsp, available);
    return available;
}

int vv_decoder_restart(vv_decoder *decoder)
{
    if (!decoder)
        return VV_INVALID;
    int result = vorbis_synthesis_restart(&decoder->dsp);
    if (result)
        return VV_INVALID;
    decoder->sequence = 3;
    decoder->ended = 0;
    return VV_OK;
}

#ifdef VV_ENABLE_PACKET_BATCH
static unsigned useful_packet_count(vv_decoder *decoder, const vv_encoded_packet *packets,
                                     unsigned count, unsigned frames)
{
    codec_setup_info *setup = decoder->setup->info.codec_setup;
    unsigned previous = (unsigned) setup->blocksizes[decoder->dsp.W];
    unsigned projected = 0;
    int primed = decoder->dsp.pcm_returned != -1;

    for (unsigned i = 0; i < count; ++i) {
        ogg_packet packet = {0};
        packet.packet = (unsigned char *) packets[i].data;
        packet.bytes = packets[i].bytes;
        long block = vorbis_packet_blocksize(&decoder->setup->info, &packet);
        if (block < 0)
            return i + 1;  /* Preserve the decoder's ordered error handling. */

        /* Adjacent quarter-blocks determine the available overlap. The first
         * packet primes the stream; granule trimming may reduce this estimate. */
        if (primed)
            projected += previous / 4 + (unsigned) block / 4;
        primed = 1;
        previous = (unsigned) block;
        if (projected >= frames)
            return i + 1;
    }
    return count;
}

int vv_decoder_decode_many(vv_decoder *decoder, const vv_encoded_packet *packets,
                           unsigned count, int16_t *pcm, unsigned frames,
                           unsigned *written, unsigned *consumed)
{
    *written = *consumed = 0;
    if (!decoder || decoder->ended || !count || count > VV_BATCH_TASKS || !frames)
        return VV_INVALID;
    if (vorbis_synthesis_pcmout(&decoder->dsp, NULL) > 0)
        return VV_NEED_OUTPUT;

    unsigned limit = vv_batch_limit(&decoder->dsp);
    codec_setup_info *setup = decoder->setup->info.codec_setup;
    if (limit >= 2 && count >= 2) {
        if (count > limit)
            count = limit;
        count = useful_packet_count(decoder, packets, count, frames);
    }
    /* Tiny reads use the serial path. Avoid synthesizing a full group when
     * only a small output tail can be committed to this bounded request. */
    if (limit < 2 || count < 2 || frames < (unsigned) setup->blocksizes[0] / 2) {
        int status = vv_decoder_submit(decoder, packets[0].data, packets[0].bytes,
                                       packets[0].granule, packets[0].eos);
        if (status != VV_OK)
            return status;
        *consumed = 1;
        int got = vv_decoder_read(decoder, pcm, frames);
        if (got < 0)
            return got;
        *written = (unsigned) got;
        return VV_OK;
    }
    ogg_packet encoded[VV_BATCH_TASKS] = {{0}};
    vorbis_block *blocks[VV_BATCH_TASKS];
    int statuses[VV_BATCH_TASKS];
    for (unsigned i = 0; i < count; ++i) {
        encoded[i].packet = (unsigned char *) packets[i].data;
        encoded[i].bytes = packets[i].bytes;
        encoded[i].packetno = decoder->sequence + i;
        encoded[i].granulepos = packets[i].granule;
        encoded[i].e_o_s = packets[i].eos;
    }
    int status = vv_batch_synthesize(&decoder->dsp, encoded, count, blocks, statuses);
    if (status != VV_OK)
        return status;

    for (unsigned i = 0; i < count; ++i) {
        if (statuses[i] || vorbis_synthesis_blockin(&decoder->dsp, blocks[i]))
            return VV_BAD_PACKET;
        ++decoder->sequence;
        decoder->ended = !!packets[i].eos;
        ++*consumed;
        int got = vv_decoder_read(decoder, pcm + *written * decoder->setup->info.channels,
                                  frames - *written);
        if (got < 0)
            return got;
        *written += (unsigned) got;
        if (*written == frames)
            break;
    }
    /* Uncommitted blocks change no stream state. Their packets are offered
     * again by the caller, preserving the existing partial-consumption API. */
    return VV_OK;
}
#endif
