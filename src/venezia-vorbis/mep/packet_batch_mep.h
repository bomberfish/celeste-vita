/* Firmware mapping helpers run only on firmware stacks. */
#ifndef VV_PACKET_BATCH_MEP_H
#define VV_PACKET_BATCH_MEP_H

#include <stdint.h>

typedef struct {
    void *physical;
    unsigned size;
    void *mapped;
} vv_mep_memory;

void vv_batch_begin(void *resource, uint32_t *result,
                    vv_mep_memory *workspace, vv_mep_memory *tasks);
void vv_batch_set_firmware_stack(void *stack);
int vv_batch_end(void);

#endif
