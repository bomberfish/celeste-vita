/* Small fixed dictionary for repetitive RPC diagnostics, with no allocation.
 * This changes only storage: the emitted trace remains byte-for-byte identical. */
#include "trace_pack.h"
#include <string.h>

static const char *const words[] = {
    "kernel decoder rpc begin operation=", "kernel decoder rpc end operation=",
    "kernel decoder unlock=", " result=", " magic=", " status=", " firmware_sp=",
    " stack_peak=", " elapsed_us=", " start_us=", " restored_clock=", " clock=",
    " prior_clock=", "00000000", "56564a31"
};

size_t vnz_trace_pack(const char *line, unsigned char *output, size_t capacity)
{
    size_t used = 0;
    while (*line) {
        unsigned token;
        for (token = 0; token < sizeof(words) / sizeof(words[0]); ++token) {
            if (*line == *words[token] && !strncmp(line, words[token], strlen(words[token])))
                break;
        }
        if (used == capacity)
            return 0;
        if (token < sizeof(words) / sizeof(words[0])) {
            output[used++] = 0x80 + token;
            line += strlen(words[token]);
        } else {
            unsigned char value = *line++;
            if (value >= 0x80) {
                output[used++] = 0xff;
                if (used == capacity)
                    return 0;
            }
            output[used++] = value;
        }
    }
    if (used == capacity)
        return 0;
    output[used++] = 0;
    return used;
}

size_t vnz_trace_unpack(const unsigned char *record, size_t bytes,
                        char *output, size_t capacity)
{
    size_t used = 0;
    if (!bytes || record[bytes - 1] != 0)
        return 0;
    for (size_t i = 0; i + 1 < bytes; ++i) {
        unsigned value = record[i];
        if (!value)
            return 0;
        if (value == 0xff) {
            if (++i + 1 >= bytes || record[i] < 0x80)
                return 0;
            value = record[i];
        } else if (value >= 0x80) {
            unsigned token = value - 0x80;
            if (token >= sizeof(words) / sizeof(words[0]))
                return 0;
            size_t length = strlen(words[token]);
            if (length > capacity - used)
                return 0;
            memcpy(output + used, words[token], length);
            used += length;
            continue;
        }
        if (used == capacity)
            return 0;
        output[used++] = value;
    }
    if (used == capacity)
        return 0;
    output[used++] = '\n';
    return used;
}
