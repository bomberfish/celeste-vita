/* Retain decoder state across RPCs. The wrapper opens/closes private memory
 * on every call, so fail before dereferencing state if its address changes. */
#include "vnz_vorbis_jobs.h"
#include "service_layout.h"
#include <stdint.h>
#include <string.h>
#ifdef VV_ENABLE_IVC2_MDCT32
#include "mdct32_ivc2.h"
#endif
#ifdef VV_ENABLE_IVC2_PCM
#include "pcm_ivc2.h"
#endif

void vv_arena_init(void *, size_t);
size_t vv_arena_peak(void);

#define SERVICE_MAGIC 0x56564a31u

#ifdef VV_ENABLE_JOB_SERVICE
const uint32_t vv_service_layout[VV_LAYOUT_WORDS]
    __attribute__((section(".vv_layout"), used)) = VV_LAYOUT_VALUES;
#endif

typedef struct {
    uint32_t magic;
    unsigned char *workspace;
    vv_jobs jobs;
} Service;

typedef char service_fits_reserved_page[sizeof(Service) <= 0x1000 ? 1 : -1];
typedef char request_fits_reserved_buffer[VV_JOB_INPUT_LIMIT <= VV_LAYOUT_REQUEST_BYTES ? 1 : -1];
typedef char pcm_fits_reserved_buffer[VV_JOB_OUTPUT_LIMIT <= VV_LAYOUT_PCM_BYTES ? 1 : -1];

void vv_fixture_decode(uint32_t *result, unsigned char *workspace)
{
    unsigned bytes = result[2];
    result[0] = SERVICE_MAGIC;
    result[1] = (unsigned) VV_INVALID;
    if (bytes < 16 || bytes > VV_JOB_INPUT_LIMIT)
        return;
    Service *service = (void *) workspace;
    const unsigned char *request = workspace + VV_LAYOUT_REQUEST_OFFSET - VV_LAYOUT_WORKSPACE_OFFSET;
    unsigned operation = request[0] | (unsigned) request[1] << 8 |
                         (unsigned) request[2] << 16 | (unsigned) request[3] << 24;
    if (operation == 0) {
        if (bytes != 16 || service->magic)
            return;
#ifdef VV_ENABLE_IVC2_MDCT32
        if (vv_mdct32_selftest() != 0)
            return;
#endif
#ifdef VV_ENABLE_IVC2_PCM
        if (vv_pcm16_selftest() != 0)
            return;
#endif
        vv_arena_init(workspace + VV_LAYOUT_HEAP_OFFSET - VV_LAYOUT_WORKSPACE_OFFSET,
                      VV_LAYOUT_HEAP_BYTES);
        vv_jobs_init(&service->jobs);
        service->workspace = workspace;
        service->magic = SERVICE_MAGIC;
        result[1] = VV_OK;
        return;
    }
    if (service->magic != SERVICE_MAGIC || service->workspace != workspace)
        return;
    if (operation == 0xffffffffu) {
        if (bytes != 16)
            return;
        vv_jobs_clear(&service->jobs);
        service->magic = 0;
        result[1] = VV_OK;
        result[7] = vv_arena_peak();
        return;
    }
    vv_job_reply reply;
    vv_jobs_execute(&service->jobs, request, bytes,
                     (void *) (workspace + VV_LAYOUT_PCM_OFFSET - VV_LAYOUT_WORKSPACE_OFFSET),
                     VV_JOB_OUTPUT_LIMIT, &reply);
    result[1] = (uint32_t) reply.status;
    result[2] = reply.handle;
    result[3] = reply.packets_consumed;
    result[4] = reply.frames;
    result[5] = reply.channels;
    result[6] = reply.rate;
    result[7] = vv_arena_peak();
}
