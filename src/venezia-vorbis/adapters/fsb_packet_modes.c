/* Optional bridge from an FSB setup packet to the decoder's parsed modes. */
#include "vnz_vorbis_fsb.h"

int vv_fsb_read_packet_modes(const vv_fsb_source *source, const unsigned char *setup,
                             size_t setup_bytes, vv_packet_modes *modes)
{
    if (!source || !setup || !modes || setup_bytes > UINT32_MAX ||
        source->channels < 1 || source->channels > 2 || !source->rate)
        return VV_INVALID;
    uint8_t identification[30] = {1, 'v', 'o', 'r', 'b', 'i', 's'};
    const uint8_t comment[16] = {3, 'v', 'o', 'r', 'b', 'i', 's',
                                0, 0, 0, 0, 0, 0, 0, 0, 1};
    identification[11] = (uint8_t) source->channels;
    for (unsigned i = 0; i < 4; ++i)
        identification[12 + i] = source->rate >> (i * 8);
    identification[28] = source->block_sizes;
    identification[29] = 1;
    const uint8_t *headers[3] = {identification, comment, setup};
    const uint32_t lengths[3] = {sizeof(identification), sizeof(comment), (uint32_t) setup_bytes};
    vv_setup *parsed = NULL;
    int result = vv_setup_create(headers, lengths, &parsed);
    if (result == VV_OK)
        result = vv_setup_get_packet_modes(parsed, modes);
    vv_setup_release(parsed);
    return result;
}
