/* Independent floating-point libvorbis comparison against the fixed PCM. */
#include <vorbis/codec.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned read32(const unsigned char *p)
{
    return p[0] | (unsigned) p[1] << 8 | (unsigned) p[2] << 16 | (unsigned) p[3] << 24;
}

static unsigned char *packet(FILE *file, unsigned *bytes)
{
    unsigned char count[4];
    if (fread(count, 1, 4, file) != 4)
        return NULL;
    *bytes = read32(count);
    if (!*bytes || *bytes > 256 * 1024)
        return NULL;
    unsigned char *data = malloc(*bytes);
    if (!data || fread(data, 1, *bytes, file) != *bytes)
        return NULL;
    return data;
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    FILE *fixture = fopen(argv[1], "rb"), *reference = fopen(argv[2], "rb");
    unsigned char header[8];
    if (!fixture || !reference || fread(header, 1, 8, fixture) != 8 ||
        memcmp(header, "VVP1", 4))
        return 1;
    unsigned expected = read32(header + 4);
    vorbis_info info;
    vorbis_comment comments;
    vorbis_dsp_state dsp;
    vorbis_block block;
    vorbis_info_init(&info);
    vorbis_comment_init(&comments);
    for (int i = 0; i < 3; ++i) {
        ogg_packet input = {0};
        unsigned bytes;
        input.packet = packet(fixture, &bytes);
        input.bytes = bytes;
        input.b_o_s = i == 0;
        input.packetno = i;
        if (!input.packet || vorbis_synthesis_headerin(&info, &comments, &input))
            return 1;
        free(input.packet);
    }
    if (vorbis_synthesis_init(&dsp, &info) || vorbis_block_init(&dsp, &block))
        return 1;
    if (fread(header, 1, 4, fixture) != 4)
        return 1;
    unsigned count = read32(header), frames = 0, maximum = 0;
    double squared = 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned bytes;
        ogg_packet input = {0};
        input.packet = packet(fixture, &bytes);
        input.bytes = bytes;
        input.packetno = i + 3;
        input.e_o_s = i + 1 == count;
        input.granulepos = input.e_o_s ? (int64_t) expected : -1;
        if (!input.packet || vorbis_synthesis(&block, &input) ||
            vorbis_synthesis_blockin(&dsp, &block))
            return 1;
        free(input.packet);
        float **pcm;
        int available = vorbis_synthesis_pcmout(&dsp, &pcm);
        for (int frame = 0; frame < available; ++frame) {
            for (int channel = 0; channel < info.channels; ++channel) {
                int value = (int) floorf(pcm[channel][frame] * 32768.0f);
                if (value > 32767)
                    value = 32767;
                if (value < -32768)
                    value = -32768;
                int16_t actual;
                if (fread(&actual, sizeof(actual), 1, reference) != 1)
                    return 1;
                unsigned difference = abs(actual - value);
                if (difference > maximum)
                    maximum = difference;
                squared += (double) difference * difference;
            }
        }
        frames += available;
        vorbis_synthesis_read(&dsp, available);
    }
    int result = frames != expected || fgetc(reference) != EOF || maximum > 4;
    printf("%s frames=%u max_lsb=%u rms_lsb=%.6f\n", result ? "FAIL" : "PASS",
           frames, maximum, sqrt(squared / (frames * info.channels)));
    vorbis_block_clear(&block);
    vorbis_dsp_clear(&dsp);
    vorbis_comment_clear(&comments);
    vorbis_info_clear(&info);
    fclose(fixture);
    fclose(reference);
    return result;
}
