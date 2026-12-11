/* Native backend for synchronous packet batches. All decoder state is
 * protected during synthesis; each child owns its block, scratch and stack. */
#include "packet_batch_mep.h"
#include "../packet_batch.h"
#include "../packet_scratch_bound.h"
#include "service_layout.h"
#include <stddef.h>
#include <string.h>

#define IMAGE_BASE 0x20000000u
#define TASK_MAGIC 0x56504231u
#define STACK_GUARD 0x53544231u

typedef int (*ThreadEntry)(int, int, int, int);

typedef struct {
    vorbis_block block;
    ogg_packet packet;
    size_t bound;
    int status;
    unsigned magic;
    unsigned core;
} Task;

typedef char task_header_fits[sizeof(Task) <= VV_LAYOUT_TASK_SCRATCH ? 1 : -1];
typedef char tasks_avoid_pcm[
    VV_LAYOUT_TASK_OFFSET + VV_BATCH_TASKS * VV_LAYOUT_TASK_STRIDE <= VV_LAYOUT_PCM_OFFSET ? 1 : -1];
typedef char scratch_avoids_stack[
    VV_LAYOUT_TASK_SCRATCH + VV_BATCH_SCRATCH_BYTES <= VV_LAYOUT_TASK_STACK ? 1 : -1];
typedef char stack_fits[
    VV_LAYOUT_TASK_STACK + VV_LAYOUT_STACK_BYTES <= VV_LAYOUT_TASK_STRIDE ? 1 : -1];

/* One kernel owner executes RPCs serially. Children never access this state. */
static struct {
    void *resource;
    void *firmware_stack;
    uint32_t *result;
    vv_mep_memory *workspace;
    vv_mep_memory *tasks;
    int context;
    int fatal;
} call;

static void create_memory(vv_mep_memory *memory, unsigned address, unsigned size)
{
    void (*create)(vv_mep_memory *, void *, unsigned) = (void *) 0x4085fc14;
    create(memory, (void *) address, size);
}

static void *open_private(vv_mep_memory *memory)
{
    void *(*open)(vv_mep_memory *) = (void *) 0x4085fc82;
    return open(memory);
}

static void close_private(vv_mep_memory *memory)
{
    void *(*close)(vv_mep_memory *) = (void *) 0x4085fcbc;
    close(memory);
}

void vv_batch_begin(void *resource, uint32_t *result,
                    vv_mep_memory *workspace, vv_mep_memory *tasks)
{
    memset(&call, 0, sizeof(call));
    call.resource = resource;
    call.result = result;
    call.workspace = workspace;
    call.tasks = tasks;
    for (unsigned i = 10; i < 17; ++i)
        result[i] = 0;
}

void vv_batch_set_firmware_stack(void *stack)
{
    call.firmware_stack = stack;
}

int vv_batch_end(void)
{
    if (call.fatal)
        return -1;
    if (call.context) {
        int (*destroy)(int) = (void *) 0x4080767e;
        call.result[16] = (unsigned) destroy(call.context);
    }
    return 0;
}

unsigned vv_batch_limit(const vorbis_dsp_state *dsp)
{
    size_t bound = vv_packet_scratch_bound(dsp->vi);
    return bound && bound <= VV_BATCH_SCRATCH_BYTES ? VV_BATCH_TASKS : 0;
}

void vv_batch_child_decode(Task *task)
{
    unsigned char *base = (void *) task;
    void *scratch = base + VV_LAYOUT_TASK_SCRATCH;
    task->status = vorbis_synthesis(&task->block, &task->packet);
    if (task->block.localstore != scratch ||
        task->block.localalloc != VV_BATCH_SCRATCH_BYTES ||
        task->block.reap || task->block.totaluse ||
        (size_t) task->block.localtop > task->bound)
        return;
    __asm__ volatile ("ldc %0, $id" : "=r" (task->core));
    task->magic = TASK_MAGIC;
}

static int child(int index, int unused1, int unused2, int unused3)
{
    if ((unsigned) index >= VV_BATCH_TASKS || unused1 || unused2 || unused3)
        return -1;
    void *(*open_protected)(vv_mep_memory *) = (void *) 0x4085fcf6;
    void *(*close_protected)(vv_mep_memory *) = (void *) 0x4085fd30;
    vv_mep_memory source;
    vv_mep_memory private;
    unsigned address = IMAGE_BASE + VV_LAYOUT_TASK_OFFSET + index * VV_LAYOUT_TASK_STRIDE;
    create_memory(&source, IMAGE_BASE + VV_LAYOUT_WORKSPACE_OFFSET, VV_LAYOUT_WORKSPACE_BYTES);
    create_memory(&private, address, VV_LAYOUT_TASK_STRIDE);
    void *source_base = open_protected(&source);
    if (source_base != (void *) (IMAGE_BASE + VV_LAYOUT_WORKSPACE_OFFSET)) {
        if (source_base)
            close_protected(&source);
        return -2;
    }
    unsigned char *private_base = open_private(&private);
    if (private_base != (void *) address) {
        if (private_base)
            close_private(&private);
        close_protected(&source);
        return -3;
    }
    extern void vv_batch_child_with_stack(Task *, void *);
    vv_batch_child_with_stack((void *) private_base,
                              private_base + VV_LAYOUT_TASK_STACK + VV_LAYOUT_STACK_BYTES);
    close_private(&private);
    close_protected(&source);
    return 0;
}

/* Called through the stack veneer; no parent decoder frame is on this stack. */
int vv_batch_dispatch(unsigned count)
{
    int (*create_context)(unsigned, void *) = (void *) 0x408073d0;
    void *(*acquire)(int) = (void *) 0x40807756;
    int (*prepare)(void *, unsigned, unsigned, ThreadEntry,
                   int, int, int, int, unsigned, unsigned) = (void *) 0x408077bc;
    int (*commit)(void *) = (void *) 0x40807778;
    unsigned (*current_thread)(void) = (void *) 0x40806634;
    unsigned (*wait_event)(unsigned) = (void *) 0x408066be;
    if (!call.context)
        call.context = create_context(VV_BATCH_TASKS, call.resource);
    if (!call.context)
        return VV_NOMEM;

    close_private(call.tasks);
    close_private(call.workspace);
    void *context = acquire(call.context);
    unsigned owner = current_thread();
    int failed = 0;
    for (unsigned i = 0; i < count; ++i) {
        failed |= prepare(context, i, 0, child, i, 0, 0, 0, owner, 0x80000000u >> i);
    }
    failed |= commit(context);
    if (failed)
        goto fatal;
    for (unsigned i = 0; i < count; ++i) {
        unsigned bit = 0x80000000u >> i;
        if (!(wait_event(bit) & bit))
            failed = 1;
    }
    if (failed)
        goto fatal;
    if (open_private(call.workspace) != (void *) (IMAGE_BASE + VV_LAYOUT_WORKSPACE_OFFSET))
        goto fatal;
    if (open_private(call.tasks) != (void *) (IMAGE_BASE + VV_LAYOUT_TASK_OFFSET))
        goto fatal;
    return VV_OK;

fatal:
    /* The caller unwinds without dereferencing decoder/task memory. The
     * outer RPC returns an error and ARM retains every engine resource. */
    call.fatal = 1;
    call.result[13] = 1;
    return VV_INVALID;
}

int vv_batch_synthesize(vorbis_dsp_state *dsp, ogg_packet *packets, unsigned count,
                        vorbis_block **blocks, int *statuses)
{
    extern int vv_batch_on_firmware(unsigned, void *);
    if (!count || count > vv_batch_limit(dsp) || !call.firmware_stack)
        return VV_INVALID;
    unsigned char *base = call.tasks->mapped;
    for (unsigned i = 0; i < count; ++i) {
        Task *task = (void *) (base + i * VV_LAYOUT_TASK_STRIDE);
        memset(task, 0, sizeof(*task));
        vorbis_block_init(dsp, &task->block);
        task->block.localstore = (unsigned char *) task + VV_LAYOUT_TASK_SCRATCH;
        task->block.localalloc = VV_BATCH_SCRATCH_BYTES;
        task->packet = packets[i];
        task->bound = vv_packet_scratch_bound(dsp->vi);
        unsigned *guard = (void *) ((unsigned char *) task + VV_LAYOUT_TASK_STACK);
        for (unsigned j = 0; j < 16; ++j)
            guard[j] = STACK_GUARD + j;
    }
    int status = vv_batch_on_firmware(count, call.firmware_stack);
    if (status != VV_OK)
        return status;
    ++call.result[10];
    call.result[11] += count;
    if (count > call.result[12])
        call.result[12] = count;
    for (unsigned i = 0; i < count; ++i) {
        Task *task = (void *) (base + i * VV_LAYOUT_TASK_STRIDE);
        unsigned *guard = (void *) ((unsigned char *) task + VV_LAYOUT_TASK_STACK);
        for (unsigned j = 0; j < 16; ++j) {
            if (guard[j] != STACK_GUARD + j)
                call.result[14] = call.fatal = 1;
        }
        if (task->magic != TASK_MAGIC)
            call.result[13] = call.fatal = 1;
        if (call.fatal)
            return VV_INVALID;
        unsigned core = (task->core >> 16) - 0x30;
        if (core < 6)
            call.result[15] |= 1u << core;
        blocks[i] = &task->block;
        statuses[i] = task->status;
    }
    return VV_OK;
}
