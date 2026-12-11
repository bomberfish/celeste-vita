/* Isolated dispatch/join and cache handoff test using VVNZRunner's wrappers.
 * No decoder state, allocator, or parent's private mapping enters the child. */
#include <stdint.h>

typedef struct {
    void *physical;
    unsigned bytes;
    void *mapped;
} Memory;

typedef int (*ThreadEntry)(int, int, int, int);

#define REGION_ADDRESS 0x203f0000u
#define REGION_BYTES 0x10000u
#define WORDS (REGION_BYTES / sizeof(uint32_t))
#define GUARD_WORDS 16u
#define PASSES 4u
#define COMPLETE 0x56544831u

static void create_memory(Memory *memory)
{
    void (*create)(Memory *, void *, unsigned) = (void *) 0x4085fc14;
    create(memory, (void *) REGION_ADDRESS, REGION_BYTES);
}

static uint32_t *open_private(Memory *memory)
{
    void *(*open)(Memory *) = (void *) 0x4085fc82;
    return open(memory);
}

static void close_private(Memory *memory)
{
    void *(*close)(Memory *) = (void *) 0x4085fcbc;
    close(memory);
}

static uint32_t input_word(unsigned index, unsigned seed)
{
    return index * 2654435761u ^ seed;
}

static uint32_t transform(uint32_t value, unsigned seed)
{
    return ((value << 5) | (value >> 27)) * 1664525u + seed;
}

static int child(int address, int bytes, int seed, int reserved)
{
    if ((unsigned) address != REGION_ADDRESS || bytes != REGION_BYTES || reserved)
        return -1;
    Memory region;
    create_memory(&region);
    uint32_t *data = open_private(&region);
    if (!data)
        return -2;
    for (unsigned i = GUARD_WORDS; i < WORDS - GUARD_WORDS; ++i)
        data[i] = transform(data[i], (unsigned) seed);
    data[0] = COMPLETE;
    data[1] = (unsigned) seed;
    data[2] = WORDS - 2 * GUARD_WORDS;
    close_private(&region);
    return 0;
}

int vv_vthread_smoke(void *resource, uint32_t *result)
{
    int (*create_context)(unsigned, void *) = (void *) 0x408073d0;
    int (*execute)(int, int, ThreadEntry, int, int, int, int) = (void *) 0x4085fd6a;
    int (*delete_context)(int) = (void *) 0x4080767e;
    Memory region;
    unsigned digest = 2166136261u;
    result[10] = result[11] = result[12] = result[13] = 0;
    create_memory(&region);
    int context = create_context(1, resource);
    if (!context)
        return -1;
    int failed = 0;
    for (unsigned pass = 0; pass < PASSES && !failed; ++pass) {
        unsigned seed = 0x193726afu + pass * 7919u;
        uint32_t *data = open_private(&region);
        if (!data) {
            failed = 1;
            break;
        }
        for (unsigned i = 0; i < WORDS; ++i)
            data[i] = input_word(i, seed);
        // Publish before dispatch; the parent holds no private child mapping.
        close_private(&region);
        if (execute(context, 0, child, REGION_ADDRESS, REGION_BYTES, seed, 0)) {
            failed = 2;
            break;
        }
        data = open_private(&region);
        if (!data) {
            failed = 3;
            break;
        }
        for (unsigned i = 0; i < WORDS; ++i) {
            unsigned expected = input_word(i, seed);
            if (i >= GUARD_WORDS && i < WORDS - GUARD_WORDS)
                expected = transform(expected, seed);
            if (i == 0)
                expected = COMPLETE;
            else if (i == 1)
                expected = seed;
            else if (i == 2)
                expected = WORDS - 2 * GUARD_WORDS;
            if (data[i] != expected)
                failed = 4;
            digest = (digest ^ data[i]) * 16777619u;
        }
        close_private(&region);
        if (!failed)
            ++result[11];
    }
    /* The sample ignores this return and the firmware does not define a
     * success code. Preserve it as a diagnostic, not a failure predicate. */
    result[14] = (unsigned) delete_context(context);
    result[12] = WORDS * result[11];
    result[13] = digest;
    result[10] = failed ? (unsigned) -failed : COMPLETE;
    return failed ? -1 : 0;
}
