/* Validate mismatched providers before allocation or firmware access. */
#include "../mep/service_layout.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    unsigned char storage[0x1001] = {0};
    unsigned char *image = storage + 1;
    const uint32_t values[VV_LAYOUT_WORDS] = VV_LAYOUT_VALUES;
    for (unsigned i = 0; i < VV_LAYOUT_WORDS; ++i) {
        for (unsigned byte = 0; byte < 4; ++byte)
            image[VV_LAYOUT_DESCRIPTOR_OFFSET + i * 4 + byte] = values[i] >> (byte * 8);
    }
    assert(vv_service_layout_matches(image, 0x1000));
    assert(!vv_service_layout_matches(NULL, 0x1000));
    for (size_t bytes = 0; bytes < VV_LAYOUT_DESCRIPTOR_OFFSET + VV_LAYOUT_WORDS * 4; ++bytes)
        assert(!vv_service_layout_matches(image, bytes));
    for (unsigned i = 0; i < VV_LAYOUT_WORDS * 4; ++i) {
        image[VV_LAYOUT_DESCRIPTOR_OFFSET + i] ^= 1;
        assert(!vv_service_layout_matches(image, 0x1000));
        image[VV_LAYOUT_DESCRIPTOR_OFFSET + i] ^= 1;
    }
    /* Exchange the complete layout, not just its size field. */
    const unsigned indices[] = {2, 8, 9, 11};
#ifdef VV_COMPACT_SERVICE
    const uint32_t other[] = {0x400000, 0x1bf000, 0x200000, 0x300000};
#else
    const uint32_t other[] = {0x200000, 0x19f000, 0x1e0000, 0x1f0000};
#endif
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned byte = 0; byte < 4; ++byte)
            image[VV_LAYOUT_DESCRIPTOR_OFFSET + indices[i] * 4 + byte] = other[i] >> (byte * 8);
    }
    assert(!vv_service_layout_matches(image, 0x1000));
    memset(image, 0, 0x1000);
#ifdef VV_COMPACT_SERVICE
    assert(!vv_service_layout_matches(image, 0x1000));
#else
    assert(vv_service_layout_matches(image, 0x1000));
#endif
    puts("PASS descriptor bounds, corruption, unaligned input and mismatched layouts");
    return 0;
}
