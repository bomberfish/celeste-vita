#define _POSIX_C_SOURCE 200809L
#include "vnz_vorbis_layout.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    FILE *file;
    uint64_t payload_start, payload_end, bytes_read;
    unsigned calls, fail_call;
    int forbid_payload;
} Reader;

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

static int read_at(void *opaque, uint64_t offset, void *data, size_t bytes)
{
    Reader *reader = opaque;
    if (++reader->calls == reader->fail_call || offset > INT64_MAX ||
        bytes > UINT64_MAX - offset ||
        (reader->forbid_payload && offset < reader->payload_end &&
         offset + bytes > reader->payload_start))
        return -1;
    reader->bytes_read += bytes;
    if (fseeko(reader->file, (off_t) offset, SEEK_SET))
        return -1;
    return fread(data, 1, bytes, reader->file) == bytes ? 0 : -1;
}

static int write_file(const char *directory, const char *name, const void *data, size_t bytes)
{
    char path[4096];
    if (snprintf(path, sizeof(path), "%s/%s", directory, name) >= (int) sizeof(path))
        return -1;
    FILE *file = fopen(path, "wb");
    if (!file)
        return -1;
    int result = fwrite(data, 1, bytes, file) == bytes ? 0 : -1;
    return fclose(file) ? -1 : result;
}

static void write32(unsigned char *data, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        data[i] = (unsigned char) (value >> (8 * i));
}

static int synthetic_layout(void)
{
    /* One stereo sample with authored loop points, a Vorbis setup and an
     * extended channel chunk. Removing the middle chunk must preserve both. */
    unsigned char bank[137] = {0};
    memcpy(bank, "FSB5", 4);
    write32(bank + 4, 1);
    write32(bank + 8, 1);
    write32(bank + 12, 37);
    write32(bank + 16, 8);
    write32(bank + 20, 32);
    write32(bank + 24, 15);
    uint64_t sample = ((uint64_t) 100 << 34) | (9 << 1) | 1;
    write32(bank + 60, (uint32_t) sample);
    write32(bank + 64, (uint32_t) (sample >> 32));
    write32(bank + 68, (3u << 25) | (8 << 1) | 1);
    write32(bank + 72, 10);
    write32(bank + 76, 99);
    write32(bank + 80, (11u << 25) | (8 << 1) | 1);
    write32(bank + 84, 0x12345678);
    write32(bank + 92, (1u << 25) | (1 << 1));
    bank[96] = 2;
    write32(bank + 97, 4);
    bank[101] = 'x';
    Reader reader = {.file = tmpfile(), .payload_start = 105, .payload_end = sizeof(bank),
                     .forbid_payload = 1};
    if (!reader.file || fwrite(bank, 1, sizeof(bank), reader.file) != sizeof(bank))
        return -1;
    vv_fsb_index *index = vv_fsb_index_open(read_at, &reader, 0, sizeof(bank), 0xb8);
    vv_fsb_layout_options options = {2048, 131072, 0, 0};
    vv_fsb_layout layout = {0};
    int result = -1;
    if (!index || vv_fsb_layout_build(read_at, &reader, sizeof(bank), index, &options, &layout))
        goto finished;
    if (layout.count != 1 || layout.prefix_bytes != 2048 || layout.file_bytes != 135168 ||
        layout.samples[0].frames != 100 || layout.samples[0].channels != 2 ||
        layout.samples[0].bytes != 400 || layout.samples[0].offset != 2048 ||
        read32(layout.prefix + 12) != 25 || read32(layout.prefix + 24) != 2 ||
        read32(layout.prefix + 68) != ((3u << 25) | (8 << 1) | 1) ||
        memcmp(layout.prefix + 72, bank + 72, 8) ||
        read32(layout.prefix + 80) != ((1u << 25) | (1 << 1)) || layout.prefix[84] != 2 ||
        memcmp(layout.prefix + 85, bank + 97, 8))
        goto finished;
    vv_fsb_layout_clear(&layout);

    /* Corrupt only the callback's temporary source, never an owned bank. */
    write32(bank + 80, (11u << 25) | (0xffffffu << 1) | 1);
    if (fseeko(reader.file, 0, SEEK_SET) || fwrite(bank, 1, sizeof(bank), reader.file) != sizeof(bank) ||
        !vv_fsb_layout_build(read_at, &reader, sizeof(bank), index, &options, &layout) ||
        layout.prefix || layout.samples)
        goto finished;
    result = 0;
finished:
    vv_fsb_layout_clear(&layout);
    vv_fsb_index_close(index);
    fclose(reader.file);
    return result;
}

int main(int argc, char **argv)
{
    if (synthetic_layout())
        return 1;
    puts("PASS synthetic loop/channel preservation and malformed chunk bounds");
    if (argc == 1)
        return 0;
    if (argc != 7) {
        fprintf(stderr, "Usage: %s bank output-directory alignment guard gap force-streaming\n", argv[0]);
        return 2;
    }
    Reader reader = {.file = fopen(argv[1], "rb")};
    if (!reader.file || fseeko(reader.file, 0, SEEK_END))
        return 1;
    off_t length = ftello(reader.file);
    uint64_t offset, fsb_bytes;
    unsigned char header[60];
    if (length < 0 || vv_fsb_locate(read_at, &reader, (uint64_t) length, &offset, &fsb_bytes) ||
        read_at(&reader, offset, header, sizeof(header)))
        return 1;
    reader.payload_start = offset + 60 + read32(header + 12) + read32(header + 16);
    reader.payload_end = reader.payload_start + read32(header + 20);
    reader.forbid_payload = 1;
    vv_fsb_index *index = vv_fsb_index_open(read_at, &reader, offset, fsb_bytes, 0xb8);
    if (!index)
        return 1;
    vv_fsb_layout_options options = {
        (uint32_t) strtoul(argv[3], NULL, 0), (uint32_t) strtoul(argv[4], NULL, 0),
        (uint32_t) strtoul(argv[5], NULL, 0), atoi(argv[6])
    };
    reader.calls = 0;
    reader.bytes_read = 0;
    vv_fsb_layout layout;
    if (vv_fsb_layout_build(read_at, &reader, (uint64_t) length, index, &options, &layout))
        return 1;
    unsigned successful_calls = reader.calls;
    uint64_t metadata_reads = reader.bytes_read;
    unsigned char *map = calloc(24 + layout.count * 16, 1);
    if (!map)
        return 1;
    memcpy(map, "VVB1", 4);
    write32(map + 4, layout.file_bytes);
    write32(map + 8, layout.prefix_bytes);
    write32(map + 12, layout.tail_offset);
    write32(map + 16, layout.tail_bytes);
    write32(map + 20, layout.count);
    for (unsigned i = 0; i < layout.count; ++i) {
        const vv_pcm_sample *sample = &layout.samples[i];
        write32(map + 24 + i * 16, sample->offset);
        write32(map + 28 + i * 16, sample->bytes);
        write32(map + 32 + i * 16, sample->frames);
        write32(map + 36 + i * 16, sample->channels);
    }
    if (write_file(argv[2], "map.bin", map, 24 + layout.count * 16) ||
        write_file(argv[2], "prefix.bin", layout.prefix, layout.prefix_bytes) ||
        write_file(argv[2], "tail.bin", layout.tail, layout.tail_bytes))
        return 1;
    printf("samples=%u virtual_bytes=%u metadata_bytes=%u source_metadata_reads=%llu calls=%u\n",
           layout.count, layout.file_bytes, layout.prefix_bytes + layout.tail_bytes,
           (unsigned long long) metadata_reads, successful_calls);
    free(map);
    vv_fsb_layout_clear(&layout);

    /* Every I/O operation can fail without publishing a partial view. Reads
     * overlapping compressed audio have already been rejected by the callback. */
    for (unsigned fail = 1; fail <= successful_calls; ++fail) {
        reader.calls = 0;
        reader.fail_call = fail;
        if (!vv_fsb_layout_build(read_at, &reader, (uint64_t) length, index, &options, &layout) ||
            layout.prefix || layout.tail || layout.samples || layout.count)
            return 1;
    }
    reader.fail_call = 0;
    vv_fsb_layout_options invalid[] = {
        {0, 0, 0, 0}, {33, 0, 0, 0}, {2048, 1, 0, 0},
        {2048, 0, 1, 0}, {2048, 0xfffff800u, 0, 0}, {2048, 0, 0xfffff800u, 0}
    };
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        if (!vv_fsb_layout_build(read_at, &reader, (uint64_t) length, index, &invalid[i], &layout))
            return 1;
    }
    vv_fsb_index_close(index);
    fclose(reader.file);
    puts("LAYOUT PASSED; no compressed payload reads, I/O failure cleanup passed");
    return 0;
}
