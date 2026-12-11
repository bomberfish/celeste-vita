/* Small arena-backed C runtime for the isolated MeP decoder experiment.
 * Each worker must own an arena; this initial image runs one worker only. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#ifdef VV_ENABLE_TRACE
void vv_trace(unsigned stage, unsigned detail)
{
    /* VVNZRunner's scratch GPO word is visible to ARM without closing the
     * decoder allocation. The diagnostic bridge saves and restores it. */
    *(volatile unsigned *) 0xf1841404 = (stage << 24) | (detail & 0xffffff);
}
#endif

typedef struct Block {
    size_t bytes;
    struct Block *next;
    struct Block *previous;
    unsigned available;
} Block;

static Block *first;
static size_t live_bytes;
static size_t peak_bytes;

void vv_arena_init(void *memory, size_t bytes)
{
    first = memory;
    first->bytes = bytes - sizeof(*first);
    first->next = NULL;
    first->previous = NULL;
    first->available = 1;
    live_bytes = peak_bytes = 0;
}

size_t vv_arena_peak(void)
{
    return peak_bytes;
}

void *malloc(size_t bytes)
{
    if (!first || bytes > (size_t) -1 - 15)
        return NULL;
    bytes = (bytes + 15) & ~(size_t) 15;
    if (!bytes)
        bytes = 16;
    for (Block *block = first; block; block = block->next) {
        if (!block->available || block->bytes < bytes)
            continue;
        if (block->bytes >= bytes + sizeof(Block) + 16) {
            Block *tail = (void *) ((unsigned char *) (block + 1) + bytes);
            tail->bytes = block->bytes - bytes - sizeof(Block);
            tail->available = 1;
            tail->previous = block;
            tail->next = block->next;
            if (tail->next)
                tail->next->previous = tail;
            block->next = tail;
            block->bytes = bytes;
        }
        block->available = 0;
        live_bytes += block->bytes;
        if (live_bytes > peak_bytes)
            peak_bytes = live_bytes;
        return block + 1;
    }
    return NULL;
}

static void merge_next(Block *block)
{
    Block *next = block->next;
    if (next && next->available) {
        block->bytes += sizeof(Block) + next->bytes;
        block->next = next->next;
        if (block->next)
            block->next->previous = block;
    }
}

void free(void *memory)
{
    if (!memory)
        return;
    Block *block = (Block *) memory - 1;
    live_bytes -= block->bytes;
    block->available = 1;
    merge_next(block);
    if (block->previous && block->previous->available)
        merge_next(block->previous);
}

void *calloc(size_t count, size_t bytes)
{
    if (count && bytes > (size_t) -1 / count)
        return NULL;
    bytes *= count;
    void *memory = malloc(bytes);
    if (memory)
        memset(memory, 0, bytes);
    return memory;
}

void *realloc(void *memory, size_t bytes)
{
    if (!memory)
        return malloc(bytes);
    if (!bytes) {
        free(memory);
        return NULL;
    }
    Block *block = (Block *) memory - 1;
    if (bytes <= block->bytes)
        return memory;
    void *replacement = malloc(bytes);
    if (replacement) {
        memcpy(replacement, memory, block->bytes);
        free(memory);
    }
    return replacement;
}

void *memcpy(void *destination, const void *source, size_t bytes)
{
    unsigned char *out = destination;
    const unsigned char *in = source;
    for (size_t i = 0; i < bytes; ++i)
        out[i] = in[i];
    return destination;
}

void *memset(void *destination, int value, size_t bytes)
{
    unsigned char *out = destination;
    for (size_t i = 0; i < bytes; ++i)
        out[i] = value;
    return destination;
}

void *memmove(void *destination, const void *source, size_t bytes)
{
    unsigned char *out = destination;
    const unsigned char *in = source;
    if (out < in)
        return memcpy(destination, source, bytes);
    while (bytes) {
        --bytes;
        out[bytes] = in[bytes];
    }
    return destination;
}

int memcmp(const void *left, const void *right, size_t bytes)
{
    const unsigned char *a = left, *b = right;
    for (size_t i = 0; i < bytes; ++i) {
        if (a[i] != b[i])
            return a[i] - b[i];
    }
    return 0;
}

size_t strlen(const char *text)
{
    size_t length = 0;
    while (text[length])
        ++length;
    return length;
}

char *strcpy(char *destination, const char *source)
{
    char *start = destination;
    while ((*destination++ = *source++) != 0) {}
    return start;
}

char *strcat(char *destination, const char *source)
{
    strcpy(destination + strlen(destination), source);
    return destination;
}

int abs(int value)
{
    return value < 0 ? -value : value;
}

long labs(long value)
{
    return value < 0 ? -value : value;
}

static void swap(unsigned char *a, unsigned char *b, size_t bytes)
{
    while (bytes--) {
        unsigned char value = *a;
        *a++ = *b;
        *b++ = value;
    }
}

static void sift(unsigned char *base, size_t root, size_t count, size_t size,
                 int (*compare)(const void *, const void *))
{
    while (root < count / 2) {
        size_t child = 2 * root + 1;
        if (child + 1 < count && compare(base + child * size,
                                        base + (child + 1) * size) < 0)
            ++child;
        if (compare(base + root * size, base + child * size) >= 0)
            break;
        swap(base + root * size, base + child * size, size);
        root = child;
    }
}

void qsort(void *memory, size_t count, size_t size,
           int (*compare)(const void *, const void *))
{
    unsigned char *base = memory;
    for (size_t root = count / 2; root;)
        sift(base, --root, count, size, compare);
    while (count > 1) {
        swap(base, base + --count * size, size);
        sift(base, 0, count, size, compare);
    }
}
