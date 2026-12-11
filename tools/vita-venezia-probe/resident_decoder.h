/* Private decoder ABI. Its library and magic are distinct from both controls
 * and the original unversioned session interface. */
#ifndef VNZ_RESIDENT_DECODER_H
#define VNZ_RESIDENT_DECODER_H

#include "resident_control.h"
#include "session.h"

#define VNZ_RESIDENT_DECODER_MAGIC 0x56524431u
#define VNZ_RESIDENT_EXECUTE 5

typedef struct {
    VnzResidentRequest lease;
    VnzProbeImage image;
} VnzResidentDecoderRequest;

typedef char VnzResidentDecoderRequestSize[
    sizeof(VnzResidentDecoderRequest) == 64 ? 1 : -1];
typedef int (*VnzResidentDecoderCall)(const VnzResidentDecoderRequest *, VnzResidentReply *);

int vnzResidentDecoder(const VnzResidentDecoderRequest *request, VnzResidentReply *reply);

#endif
