/* Real containers: metadata-only preparation and independent playback cursors. */
#define _POSIX_C_SOURCE 200809L
#include "vnz_vorbis_bank.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    FILE *file;
    uint64_t bytes, payload_start, payload_end;
    unsigned reads;
    int metadata_only, reject;
} Reader;

typedef struct {
    const char *directory;
    struct {
        uint32_t crc;
        unsigned char *packet;
        size_t bytes;
    } entries[16];
    unsigned count, lookups;
    int reject;
} Setups;

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

static unsigned char *load(const char *path, size_t *bytes)
{
    FILE *file = fopen(path, "rb");
    struct stat info;
    assert(file && !fstat(fileno(file), &info) && info.st_size > 0);
    *bytes = (size_t) info.st_size;
    unsigned char *data = malloc(*bytes);
    assert(data && fread(data, 1, *bytes, file) == *bytes && !fclose(file));
    return data;
}

static int read_at(void *context, uint64_t offset, void *data, size_t bytes)
{
    Reader *reader = context;
    ++reader->reads;
    if (reader->reject)
        return VV_INVALID;
    assert(offset <= reader->bytes && bytes <= reader->bytes - offset);
    assert(!reader->metadata_only || offset >= reader->payload_end ||
           offset + bytes <= reader->payload_start);
    return pread(fileno(reader->file), data, bytes, (off_t) offset) == (ssize_t) bytes
        ? VV_OK : VV_INVALID;
}

static int lookup(void *context, uint32_t crc, const unsigned char **packet, size_t *bytes)
{
    Setups *setups = context;
    ++setups->lookups;
    if (setups->reject)
        return VV_BAD_PACKET;
    unsigned i = 0;
    for (; i < setups->count && setups->entries[i].crc != crc; ++i)
        ;
    if (i == setups->count) {
        assert(i < sizeof(setups->entries) / sizeof(setups->entries[0]));
        char path[4096];
        int length = snprintf(path, sizeof(path), "%s/%08x.bin", setups->directory, crc);
        assert(length > 0 && (size_t) length < sizeof(path));
        setups->entries[i].crc = crc;
        setups->entries[i].packet = load(path, &setups->entries[i].bytes);
        ++setups->count;
    }
    *packet = setups->entries[i].packet;
    *bytes = setups->entries[i].bytes;
    return VV_OK;
}

static int execute(void *context, const void *request, size_t bytes,
                     int16_t *pcm, size_t capacity, vv_job_reply *reply)
{
    return vv_jobs_execute(context, request, bytes, pcm, capacity, reply);
}

int main(int argc, char **argv)
{
    if (argc != 8) {
        fprintf(stderr, "usage: %s setups bank1 sample1 pcm1 bank2 sample2 pcm2\n", argv[0]);
        return 2;
    }
    Reader readers[2] = {0};
    Setups setups = {.directory = argv[1]};
    vv_fsb_bank *banks[2];
    unsigned char *references[2];
    size_t sizes[2];
    unsigned samples[2];
    vv_fsb_layout_options options = {2048, 131072, 0, 0};
    vv_jobs jobs;
    vv_jobs_init(&jobs);
    for (unsigned i = 0; i < 2; ++i) {
        Reader *reader = &readers[i];
        reader->file = fopen(argv[2 + i * 3], "rb");
        struct stat info;
        uint64_t offset, bytes;
        unsigned char header[60];
        assert(reader->file && !fstat(fileno(reader->file), &info) && info.st_size > 0);
        reader->bytes = info.st_size;
        assert(!vv_fsb_locate(read_at, reader, reader->bytes, &offset, &bytes));
        assert(!read_at(reader, offset, header, sizeof(header)));
        reader->payload_start = offset + 60 + read32(header + 12) + read32(header + 16);
        reader->payload_end = reader->payload_start + read32(header + 20);
        reader->metadata_only = 1;
        banks[i] = vv_fsb_bank_open(read_at, reader, reader->bytes, 0xb8,
                                    &options, lookup, &setups);
        assert(banks[i]);
        samples[i] = (unsigned) strtoul(argv[3 + i * 3], NULL, 10);
        const vv_fsb_layout *layout = vv_fsb_bank_layout(banks[i]);
        assert(samples[i] < layout->count);
        references[i] = load(argv[4 + i * 3], &sizes[i]);
        assert(sizes[i] == layout->samples[samples[i]].bytes);
        printf("bank=%u samples=%u profiles=%u metadata=%u source_reads=%u\n", i,
               layout->count, vv_fsb_bank_profiles(banks[i]),
               layout->prefix_bytes + layout->tail_bytes, reader->reads);
    }
    unsigned prepared_lookups = setups.lookups;
    assert(prepared_lookups == vv_fsb_bank_profiles(banks[0]) + vv_fsb_bank_profiles(banks[1]));

    vv_fsb_file *files[4];
    for (unsigned i = 0; i < 4; ++i) {
        unsigned bank = i / 2;
        const vv_fsb_layout *layout = vv_fsb_bank_layout(banks[bank]);
        files[i] = vv_fsb_file_open(layout, vv_fsb_bank_resolve, banks[bank], execute, &jobs);
        unsigned char buffer[16];
        unsigned received;
        assert(files[i] && !vv_fsb_file_read(files[i], buffer, sizeof(buffer), &received));
        assert(received == sizeof(buffer) && !memcmp(buffer, layout->prefix, sizeof(buffer)));
        assert(!vv_fsb_file_pcm_bytes(files[i]));
        assert(!vv_fsb_file_seek(files[i], layout->samples[samples[bank]].offset));
    }
    for (unsigned i = 0; i < 2; ++i)
        readers[i].metadata_only = 0;
    size_t positions[4] = {0};
    unsigned remaining;
    do {
        remaining = 0;
        for (unsigned i = 0; i < 4; ++i) {
            unsigned bank = i / 2;
            unsigned char buffer[10003];
            size_t bytes = sizes[bank] - positions[i];
            if (!bytes)
                continue;
            ++remaining;
            if (bytes > sizeof(buffer) - i)
                bytes = sizeof(buffer) - i;
            unsigned received;
            assert(!vv_fsb_file_read(files[i], buffer, bytes, &received) && received == bytes);
            assert(!memcmp(buffer, references[bank] + positions[i], bytes));
            positions[i] += bytes;
        }
    } while (remaining);
    for (unsigned i = 0; i < 4; ++i) {
        unsigned bank = i / 2;
        const vv_fsb_layout *layout = vv_fsb_bank_layout(banks[bank]);
        for (unsigned seek = 0; seek < 8; ++seek) {
            unsigned position = (unsigned) ((seek * 1103515245u + i * 12345u) % sizes[bank]);
            unsigned char buffer[701];
            unsigned bytes = (unsigned) (sizes[bank] - position);
            if (bytes > sizeof(buffer))
                bytes = sizeof(buffer);
            unsigned received;
            assert(!vv_fsb_file_seek(files[i], layout->samples[samples[bank]].offset + position));
            assert(!vv_fsb_file_read(files[i], buffer, bytes, &received) && received == bytes);
            assert(!memcmp(buffer, references[bank] + position, bytes));
        }
        assert(!vv_fsb_file_close(files[i]));
    }
    assert(setups.lookups == prepared_lookups);
    vv_jobs_clear(&jobs);

    /* A failed second bank must not invalidate the first bank's setup cache. */
    setups.reject = 1;
    assert(!vv_fsb_bank_open(read_at, &readers[0], readers[0].bytes, 0xb8,
                             &options, lookup, &setups));
    setups.reject = 0;
    readers[0].reject = 1;
    assert(!vv_fsb_bank_open(read_at, &readers[0], readers[0].bytes, 0xb8,
                             &options, lookup, &setups));
    vv_fsb_source source;
    const unsigned char *setup;
    size_t setup_bytes;
    assert(!vv_fsb_bank_resolve(banks[1], samples[1], &source, &setup, &setup_bytes));
    assert(source.packet_modes && source.packet_modes->mode_count && setup && setup_bytes);
    assert(vv_fsb_bank_resolve(banks[1], UINT32_MAX, &source, &setup, &setup_bytes) == VV_INVALID);
    for (unsigned i = 0; i < 2; ++i) {
        vv_fsb_bank_close(banks[i]);
        fclose(readers[i].file);
        free(references[i]);
    }
    for (unsigned i = 0; i < setups.count; ++i)
        free(setups.entries[i].packet);
    puts("PASS metadata-only banks, four interleaved files, full PCM, indexed seeks and setup lifetime");
    return 0;
}
