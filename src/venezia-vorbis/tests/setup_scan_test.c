#include "vnz_vorbis_setup.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void put32(unsigned char *data, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        data[i] = (unsigned char) (value >> (i * 8));
}

int main(void)
{
    unsigned char records[64] = {0};
    unsigned char first[16] = "\x05vorbis";
    unsigned char second[16] = "\x05vorbis";
    vv_setup_region regions[] = {
        {records, sizeof(records), 0x1001},
        {first, sizeof(first), 0x3000},
        {second, sizeof(second), 0x4000}
    };
    /* An unaligned region still contains aligned records. */
    put32(records + 3, 0x3000);
    put32(records + 7, 16);
    put32(records + 11, 0x12345678);
    records[15] = 1; /* Runtime cache fields need not remain zero. */
    const unsigned char *packet = NULL;
    size_t bytes = 0;
    assert(!vv_fsb_setup_find32(regions, 3, 0x12345678, &packet, &bytes));
    assert(packet == first && bytes == sizeof(first));
    assert(vv_fsb_setup_find32(regions, 3, 0x87654321, &packet, &bytes));
    assert(!packet && !bytes);

    /* A plausible pointer must cover the complete packet inside one region. */
    put32(records + 3, 0x3001);
    assert(vv_fsb_setup_find32(regions, 3, 0x12345678, &packet, &bytes));
    put32(records + 3, 0x3000);
    put32(records + 7, 17);
    assert(vv_fsb_setup_find32(regions, 3, 0x12345678, &packet, &bytes));
    put32(records + 7, 16);
    first[0] = 0;
    assert(vv_fsb_setup_find32(regions, 3, 0x12345678, &packet, &bytes));
    first[0] = 5;

    memcpy(records + 27, records + 3, 12);
    put32(records + 27, 0x4000);
    assert(!vv_fsb_setup_find32(regions, 3, 0x12345678, &packet, &bytes));
    second[15] = 1;
    assert(vv_fsb_setup_find32(regions, 3, 0x12345678, &packet, &bytes));
    assert(!packet && !bytes);

    regions[2].address = UINT32_MAX - 7;
    assert(vv_fsb_setup_find32(regions, 3, 0x12345678, &packet, &bytes));
    regions[2].address = 0x4000;
    regions[2].data = NULL;
    assert(vv_fsb_setup_find32(regions, 3, 0x12345678, &packet, &bytes));
    puts("PASS setup scan bounds, alignment, ambiguity and mutable cache fields");
    return 0;
}
