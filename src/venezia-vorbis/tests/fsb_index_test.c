#include "vnz_vorbis_index.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const unsigned char *data;
    uint64_t base;
    size_t bytes;
    unsigned fail;
} Memory;

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

static void put32(unsigned char *data, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        data[i] = (unsigned char) (value >> (8 * i));
}

static int memory_read(void *context, uint64_t offset, void *data, size_t bytes)
{
    Memory *memory = context;
    if (memory->fail || offset < memory->base || offset - memory->base > memory->bytes ||
        bytes > memory->bytes - (size_t) (offset - memory->base))
        return -1;
    memcpy(data, memory->data + (size_t) (offset - memory->base), bytes);
    return 0;
}

static void synthetic(void)
{
    unsigned char data[256] = {0};
    memcpy(data, "FSB5", 4);
    put32(data + 4, 1);
    put32(data + 8, 1);
    put32(data + 12, 36);
    put32(data + 20, 64);
    put32(data + 24, 15);
    uint64_t packed = (UINT64_C(64) << 34) | (9 << 1) | (1 << 5) | 1;
    put32(data + 60, (uint32_t) packed);
    put32(data + 64, (uint32_t) (packed >> 32));
    put32(data + 68, (11u << 25) | (24 << 1));
    put32(data + 72, 0x12345678);
    put32(data + 76, 16);
    put32(data + 80, 32);
    put32(data + 84, 0);
    put32(data + 88, 80); /* The encoder's last block extends past trimmed EOS. */
    put32(data + 92, 32);
    Memory memory = {data, 0, 160, 0};
    vv_fsb_index *index = vv_fsb_index_open(memory_read, &memory, 0, 160, 0xb8);
    assert(index && vv_fsb_index_count(index) == 1);
    const vv_fsb_sample *sample = vv_fsb_index_sample(index, 0);
    assert(sample && sample->source.offset == 96 && sample->source.bytes == 64);
    assert(sample->source.frames == 64 && sample->source.channels == 2);
    assert(sample->source.seekpoint_count == 1 && sample->source.seekpoints[0].frame == 32);
    assert(!vv_fsb_index_sample(index, 1));
    vv_fsb_index_close(index);

    for (unsigned size = 0; size < 160; ++size) {
        memory.bytes = size;
        assert(!vv_fsb_index_open(memory_read, &memory, 0, size, 0xb8));
    }
    memory.bytes = 160;
    memory.fail = 1;
    assert(!vv_fsb_index_open(memory_read, &memory, 0, 160, 0xb8));
    memory.fail = 0;
    memory.base = UINT64_MAX - 100;
    assert(!vv_fsb_index_open(memory_read, &memory, memory.base, 160, 0xb8));
    memory.base = UINT64_C(1) << 32;
    index = vv_fsb_index_open(memory_read, &memory, memory.base, 160, 0xb8);
    assert(index && vv_fsb_index_sample(index, 0)->source.offset == memory.base + 96);
    vv_fsb_index_close(index);
    memory.base = 0;

    /* Each mutation changes one independently validated field. */
    const struct { unsigned offset; uint32_t value; } corruptions[] = {
        {4, 2}, {8, 0}, {8, 65537}, {12, 35}, {12, 37}, {24, 7},
        {68, (11u << 25) | (25 << 1)}, {68, (11u << 25) | (24 << 1) | 1},
        {72, 0}, {76, 15}, {84, 63}, {88, 31},
        {60, (uint32_t) packed | (2 << 5)}, {60, (uint32_t) packed | (2 << 7)}
    };
    for (unsigned i = 0; i < sizeof(corruptions) / sizeof(corruptions[0]); ++i) {
        unsigned position = corruptions[i].offset;
        uint32_t saved = read32(data + position);
        put32(data + position, corruptions[i].value);
        assert(!vv_fsb_index_open(memory_read, &memory, 0, 160, 0xb8));
        put32(data + position, saved);
    }
    put32(data + 88, 48);
    put32(data + 92, 0);
    assert(!vv_fsb_index_open(memory_read, &memory, 0, 160, 0xb8));
    put32(data + 88, 80);
    put32(data + 92, 32);

    unsigned char bank[192] = {0};
    memcpy(bank, "RIFF", 4);
    put32(bank + 4, sizeof(bank) - 8);
    memcpy(bank + 8, "FEV SND ", 8);
    put32(bank + 16, sizeof(bank) - 20);
    memcpy(bank + 32, data, 160);
    memory = (Memory) {bank, 0, sizeof(bank), 0};
    uint64_t offset = 0, bytes = 0;
    assert(!vv_fsb_locate(memory_read, &memory, memory.bytes, &offset, &bytes));
    assert(offset == 32 && bytes == 160);
    bank[20] = 1;
    assert(vv_fsb_locate(memory_read, &memory, memory.bytes, &offset, &bytes));
    assert(!offset && !bytes);
    bank[20] = 0;
    put32(bank + 16, sizeof(bank));
    assert(vv_fsb_locate(memory_read, &memory, memory.bytes, &offset, &bytes));
    puts("PASS index bounds, truncated headers, I/O failures, seek validation and 64-bit offsets");
}

typedef struct {
    FILE *file;
    uint64_t base, read_bytes, max_end;
} FileReader;

static int file_read(void *context, uint64_t offset, void *data, size_t bytes)
{
    FileReader *reader = context;
    if (offset < reader->base || offset - reader->base > INT64_MAX ||
        fseeko(reader->file, (off_t) (offset - reader->base), SEEK_SET) ||
        fread(data, 1, bytes, reader->file) != bytes)
        return -1;
    reader->read_bytes += bytes;
    if (offset + bytes > reader->max_end)
        reader->max_end = offset + bytes;
    return 0;
}

static void compare_bank(const char *bank, const char *sources, const char *seek)
{
    FileReader reader = { .file = fopen(bank, "rb") };
    assert(reader.file && !fseeko(reader.file, 0, SEEK_END));
    off_t length = ftello(reader.file);
    uint64_t offset, bytes;
    assert(length >= 0 && !vv_fsb_locate(file_read, &reader, (uint64_t) length, &offset, &bytes));
    unsigned char header[60];
    assert(!file_read(&reader, offset, header, sizeof(header)));
    uint64_t metadata_end = offset + 60 + read32(header + 12);
    for (unsigned high = 0; high < 2; ++high) {
        reader.base = (uint64_t) high << 32;
        reader.max_end = reader.read_bytes = 0;
        vv_fsb_index *index = vv_fsb_index_open(file_read, &reader, offset + reader.base, bytes, 0xb8);
        assert(index);
        FILE *reference = fopen(sources, "rb"), *points = fopen(seek, "rb");
        unsigned char record[32], point[8];
        assert(reference && points && fread(record, 1, 8, reference) == 8);
        unsigned count = vv_fsb_index_count(index);
        assert(!memcmp(record, "VVS1", 4) && read32(record + 4) == count);
        assert(fread(point, 1, 8, points) == 8 && !memcmp(point, "VVI1", 4));
        assert(read32(point + 4) == count);
        unsigned seek_count = 0;
        for (unsigned i = 0; i < count; ++i) {
            assert(fread(record, 1, sizeof(record), reference) == sizeof(record));
            const vv_fsb_sample *sample = vv_fsb_index_sample(index, i);
            const vv_fsb_source *source = &sample->source;
            uint64_t original = read32(record) | (uint64_t) read32(record + 4) << 32;
            assert(source->offset == original + reader.base);
            assert(source->bytes == read32(record + 8) && source->frames == read32(record + 12));
            assert(source->channels == read32(record + 16) && source->rate == read32(record + 20));
            assert(sample->setup_crc == read32(record + 24) && source->block_sizes == read32(record + 28));
            assert(fread(point, 1, 4, points) == 4 && source->seekpoint_count == read32(point));
            seek_count += source->seekpoint_count;
            for (unsigned j = 0; j < source->seekpoint_count; ++j) {
                assert(fread(point, 1, 8, points) == 8);
                assert(source->seekpoints[j].frame == read32(point));
                assert(source->seekpoints[j].packet_offset == read32(point + 4));
            }
        }
        assert(fgetc(reference) == EOF && fgetc(points) == EOF);
        assert(reader.max_end <= reader.base + metadata_end);
        printf("PASS samples=%u seekpoints=%u metadata_read_bytes=%llu high_offset=%u\n",
               count, seek_count, (unsigned long long) reader.read_bytes, high);
        fclose(reference);
        fclose(points);
        vv_fsb_index_close(index);
    }
    fclose(reader.file);
}

int main(int argc, char **argv)
{
    synthetic();
    if (argc == 4)
        compare_bank(argv[1], argv[2], argv[3]);
    else
        assert(argc == 1);
    return 0;
}
