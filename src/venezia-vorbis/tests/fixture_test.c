/* Exercise the MeP fixture parser and retained-setup loop with a host arena.
 * The reference PCM comes from the independent packet-test driver. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void vv_fixture_decode(uint32_t *, unsigned char *);

static size_t read_file(const char *name, unsigned char *data, size_t capacity)
{
    FILE *file = fopen(name, "rb");
    if (!file)
        return 0;
    size_t size = fread(data, 1, capacity, file);
    int extra = fgetc(file);
    fclose(file);
    return extra == EOF ? size : 0;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s fixture.vvp reference.pcm\n", argv[0]);
        return 2;
    }
    unsigned char *workspace = calloc(1, 0x3c0000);
    unsigned char *reference = malloc(0x100000);
    if (!workspace || !reference)
        return 1;
    size_t fixture_size = read_file(argv[1], workspace + 0x1c0000, 0x100000);
    size_t reference_size = read_file(argv[2], reference, 0x100000);
    if (!fixture_size || !reference_size)
        return 1;

    const unsigned repeats[] = {1, 8};
    for (unsigned i = 0; i < sizeof(repeats) / sizeof(repeats[0]); ++i) {
        uint32_t result[12] = {0};
        result[2] = (uint32_t) fixture_size;
        result[7] = repeats[i];
        vv_fixture_decode(result, workspace);
        if (result[0] != 0x56565031 || result[1] ||
            (uint64_t) result[3] * result[4] * 2 != reference_size ||
            memcmp(workspace + 0x2c0000, reference, reference_size)) {
            fprintf(stderr, "Fixture mismatch after %u passes\n", repeats[i]);
            return 1;
        }
        printf("PASS repeats=%u frames=%u channels=%u arena_peak=%u\n",
               repeats[i], result[3], result[4], result[5]);
    }
    free(reference);
    free(workspace);
    return 0;
}
