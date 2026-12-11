#ifndef VNZ_VORBIS_BANK_H
#define VNZ_VORBIS_BANK_H

#include "vnz_vorbis_file.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vv_fsb_bank vv_fsb_bank;
typedef int (*vv_fsb_setup_fn)(void *context, uint32_t crc,
                              const unsigned char **packet, size_t *bytes);

/* Prepare immutable metadata and packet modes, without decoding audio. The
 * source callback/context and borrowed setup packets must outlive the bank.
 * The setup lookup runs only here, never in a playback callback. */
vv_fsb_bank *vv_fsb_bank_open(vv_fsb_read_fn read_at, void *source_context,
                             uint64_t file_bytes, uint8_t block_sizes,
                             const vv_fsb_layout_options *options,
                             vv_fsb_setup_fn setup, void *setup_context);
const vv_fsb_layout *vv_fsb_bank_layout(const vv_fsb_bank *bank);
unsigned vv_fsb_bank_profiles(const vv_fsb_bank *bank);

/* Pass these directly to vv_fsb_file_open. Concurrent files may share a bank
 * when its source reader supports independent absolute reads (e.g. pread).
 * Otherwise replace read_at/context in the returned source with a per-file
 * reader. All files/streams must close before their bank is destroyed. */
int vv_fsb_bank_resolve(void *bank, unsigned sample, vv_fsb_source *source,
                        const unsigned char **setup, size_t *setup_bytes);
void vv_fsb_bank_close(vv_fsb_bank *bank);

#ifdef __cplusplus
}
#endif

#endif
