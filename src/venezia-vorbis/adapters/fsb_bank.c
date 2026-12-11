/* One immutable container owner; decoder state remains private to each file. */
#include "vnz_vorbis_bank.h"
#include <stdlib.h>

typedef struct {
    uint32_t crc, channels, rate;
    uint8_t block_sizes;
    const unsigned char *setup;
    size_t setup_bytes;
    vv_packet_modes modes;
} BankProfile;

struct vv_fsb_bank {
    vv_fsb_index *index;
    vv_fsb_layout layout;
    BankProfile *profiles;
    unsigned *sample_profiles;
    unsigned profile_count;
};

static int add_profile(vv_fsb_bank *bank, const vv_fsb_sample *sample,
                       vv_fsb_setup_fn lookup, void *context)
{
    unsigned index = bank->profile_count;
    BankProfile *grown = realloc(bank->profiles, (index + 1) * sizeof(*grown));
    if (!grown)
        return VV_NOMEM;
    bank->profiles = grown;
    BankProfile *profile = &grown[index];
    *profile = (BankProfile) {
        .crc = sample->setup_crc,
        .channels = sample->source.channels,
        .rate = sample->source.rate,
        .block_sizes = sample->source.block_sizes
    };
    if (lookup(context, profile->crc, &profile->setup, &profile->setup_bytes) ||
        vv_fsb_read_packet_modes(&sample->source, profile->setup,
                                 profile->setup_bytes, &profile->modes))
        return VV_BAD_PACKET;
    ++bank->profile_count;
    return VV_OK;
}

vv_fsb_bank *vv_fsb_bank_open(vv_fsb_read_fn read_at, void *source_context,
                             uint64_t file_bytes, uint8_t block_sizes,
                             const vv_fsb_layout_options *options,
                             vv_fsb_setup_fn setup, void *setup_context)
{
    uint64_t offset, bytes;
    if (!options || !setup ||
        vv_fsb_locate(read_at, source_context, file_bytes, &offset, &bytes))
        return NULL;
    vv_fsb_bank *bank = calloc(1, sizeof(*bank));
    if (!bank)
        return NULL;
    bank->index = vv_fsb_index_open(read_at, source_context, offset, bytes, block_sizes);
    if (!bank->index || vv_fsb_layout_build(read_at, source_context, file_bytes,
                                           bank->index, options, &bank->layout))
        goto failed;
    bank->sample_profiles = calloc(bank->layout.count, sizeof(*bank->sample_profiles));
    if (!bank->sample_profiles)
        goto failed;
    for (unsigned i = 0; i < bank->layout.count; ++i) {
        const vv_fsb_sample *sample = vv_fsb_index_sample(bank->index, i);
        unsigned profile = 0;
        for (; profile < bank->profile_count; ++profile) {
            const BankProfile *candidate = &bank->profiles[profile];
            if (candidate->crc == sample->setup_crc &&
                candidate->channels == sample->source.channels &&
                candidate->rate == sample->source.rate &&
                candidate->block_sizes == sample->source.block_sizes)
                break;
        }
        if (profile == bank->profile_count && add_profile(bank, sample, setup, setup_context))
            goto failed;
        bank->sample_profiles[i] = profile;
    }
    return bank;

failed:
    vv_fsb_bank_close(bank);
    return NULL;
}

const vv_fsb_layout *vv_fsb_bank_layout(const vv_fsb_bank *bank)
{
    return bank ? &bank->layout : NULL;
}

unsigned vv_fsb_bank_profiles(const vv_fsb_bank *bank)
{
    return bank ? bank->profile_count : 0;
}

int vv_fsb_bank_resolve(void *context, unsigned sample, vv_fsb_source *source,
                        const unsigned char **setup, size_t *setup_bytes)
{
    const vv_fsb_bank *bank = context;
    if (!bank || !source || !setup || !setup_bytes || sample >= bank->layout.count)
        return VV_INVALID;
    const BankProfile *profile = &bank->profiles[bank->sample_profiles[sample]];
    *source = vv_fsb_index_sample(bank->index, sample)->source;
    source->packet_modes = &profile->modes;
    *setup = profile->setup;
    *setup_bytes = profile->setup_bytes;
    return VV_OK;
}

void vv_fsb_bank_close(vv_fsb_bank *bank)
{
    if (!bank)
        return;
    vv_fsb_layout_clear(&bank->layout);
    vv_fsb_index_close(bank->index);
    free(bank->profiles);
    free(bank->sample_profiles);
    free(bank);
}
