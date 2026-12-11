/* Exercise direct lookups, binary-search fallbacks and truncated codewords.
 * A complete canonical tree gives an independent known bit pattern per entry. */
#include "codebook.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#ifdef VV_TEST_MEP_ARENA
static unsigned char arena[2 * 1024 * 1024] __attribute__((aligned(16)));
void vv_arena_init(void *, size_t);
#endif

int main(void)
{
#ifdef VV_TEST_MEP_ARENA
    vv_arena_init(arena, sizeof(arena));
#endif
    long lengths[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 12};
    static_codebook source = {.entries = 13, .dim = 1, .lengthlist = lengths};
    codebook book;
    assert(!vorbis_book_init_decode(&book, &source));
    unsigned cases = 0;
    for (unsigned entry = 0; entry < 13; ++entry) {
        unsigned code = (1u << entry) - 1;
        unsigned length = lengths[entry];
        for (unsigned offset = 0; offset < 8; ++offset) {
            unsigned char packet[4] = {0};
            unsigned word = code << offset;
            for (unsigned i = 0; i < sizeof(packet); ++i)
                packet[i] = word >> (i * 8);
            for (unsigned bytes = 0; bytes <= sizeof(packet); ++bytes) {
                oggpack_buffer bits;
                oggpack_readinit(&bits, packet, bytes);
                oggpack_adv(&bits, offset);
                long actual = vorbis_book_decode(&book, &bits);
                int complete = bytes * 8 >= offset + length;
                assert(actual == (complete ? (long) entry : -1));
                if (complete)
                    assert(oggpack_bits(&bits) == (long) (offset + length));
                ++cases;
            }
        }
    }
    vorbis_book_clear(&book);
    printf("PASS %u direct/fallback/EOF codebook cases\n", cases);
    return 0;
}
