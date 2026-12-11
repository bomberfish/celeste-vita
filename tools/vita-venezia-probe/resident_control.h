/* Private, versioned no-media control ABI. Separate from the decoder syscall. */
#ifndef VNZ_RESIDENT_CONTROL_H
#define VNZ_RESIDENT_CONTROL_H

#include <stdint.h>
#include "resident_lease.h"

#define VNZ_RESIDENT_MAGIC 0x56524c31u
#define VNZ_RESIDENT_VERSION 1

enum {
    VNZ_RESIDENT_QUERY = 1,
    VNZ_RESIDENT_ATTACH,
    VNZ_RESIDENT_CHECK,
    VNZ_RESIDENT_DETACH
};

typedef struct {
    uint32_t magic, version, operation, reserved;
    uint64_t observed_generation, nonce, generation;
} VnzResidentRequest;

typedef struct {
    uint32_t magic;
    int32_t status;
    uint32_t phase, owner;
    uint64_t generation;
} VnzResidentReply;

typedef char VnzResidentRequestSize[sizeof(VnzResidentRequest) == 40 ? 1 : -1];
typedef char VnzResidentReplySize[sizeof(VnzResidentReply) == 24 ? 1 : -1];
typedef int (*VnzResidentCall)(const VnzResidentRequest *, VnzResidentReply *);
int vnzResidentControl(const VnzResidentRequest *request, VnzResidentReply *reply);

#endif
