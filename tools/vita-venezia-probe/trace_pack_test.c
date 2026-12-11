/* Round-trip real traces and exercise malformed records and output limits. */
#include "trace_pack.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static size_t check(const char *line)
{
    unsigned char packed[512];
    char decoded[512];
    size_t length = strlen(line);
    size_t bytes = vnz_trace_pack(line, packed, sizeof(packed));
    assert(bytes && bytes <= sizeof(packed));
    assert(vnz_trace_unpack(packed, bytes, decoded, sizeof(decoded)) == length + 1);
    assert(!memcmp(decoded, line, length) && decoded[length] == '\n');
    for (size_t capacity = 0; capacity < bytes; ++capacity) {
        unsigned char limited[514];
        memset(limited, 0xa5, sizeof(limited));
        assert(!vnz_trace_pack(line, limited + 1, capacity));
        assert(limited[0] == 0xa5 && limited[capacity + 1] == 0xa5);
    }
    memset(decoded, 0xa5, sizeof(decoded));
    assert(!vnz_trace_unpack(packed, bytes, decoded, length));
    assert((unsigned char) decoded[length] == 0xa5);
    assert(vnz_trace_unpack(packed, bytes, decoded, length + 1) == length + 1);
    return bytes;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *input = fopen(argv[1], "r");
    assert(input);
    char line[512];
    size_t original = 0, packed = 0;
    unsigned lines = 0;
    while (fgets(line, sizeof(line), input)) {
        size_t length = strlen(line);
        assert(length && line[length - 1] == '\n');
        original += length;
        line[length - 1] = 0;
        packed += check(line);
        ++lines;
    }
    assert(!ferror(input) && fclose(input) == 0);

    uint32_t state = 1;
    for (unsigned trial = 0; trial < 10000; ++trial) {
        unsigned length = trial % 250;
        for (unsigned i = 0; i < length; ++i) {
            state = state * 1664525u + 1013904223u;
            line[i] = 1 + state % 255;
        }
        line[length] = 0;
        check(line);
    }
    const unsigned char malformed[][4] = {{0x90, 0}, {0xff, 0}, {0xff, 1, 0}, {1, 0, 2, 0}};
    const size_t lengths[] = {2, 2, 3, 4};
    for (unsigned i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i)
        assert(!vnz_trace_unpack(malformed[i], lengths[i], line, sizeof(line)));
    const unsigned char unterminated[] = {1, 2, 3};
    assert(!vnz_trace_unpack(unterminated, sizeof(unterminated), line, sizeof(line)));
    printf("PASS %u trace lines, %zu -> %zu bytes; 10000 arbitrary-byte round trips and bounds\n",
           lines, original, packed);
    return 0;
}
