#ifndef VNZ_VORBIS_FILE_H
#define VNZ_VORBIS_FILE_H

#include "vnz_vorbis_view.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vv_fsb_file vv_fsb_file;

/* Resolve one sample in the borrowed layout. The setup packet is borrowed
 * until the next resolve; source callbacks and seekpoints outlive the file.
 * Use a per-file context when the source reader maintains a file position. */
typedef int (*vv_fsb_sample_fn)(void *context, unsigned sample,
                               vv_fsb_source *source,
                               const unsigned char **setup, size_t *setup_bytes);

/* A PCM file cursor with at most one live decoder stream and bounded caches.
 * Metadata is borrowed and must remain immutable until all files close.
 * Opening/reading metadata does not open a decoder. Serialize calls on each
 * file; independent files may use different banks and callback contexts. */
vv_fsb_file *vv_fsb_file_open(const vv_fsb_layout *layout,
                             vv_fsb_sample_fn resolve, void *sample_context,
                             vv_fsb_job_fn execute, void *job_context);
int vv_fsb_file_seek(vv_fsb_file *file, uint32_t position);
uint32_t vv_fsb_file_position(const vv_fsb_file *file);
unsigned vv_fsb_file_pcm_bytes(const vv_fsb_file *file);

/* EOF is a successful short read. On error, received/position describe the
 * successfully copied prefix. A failed decoder close poisons this file: the
 * caller must recover its transport before opening more decoder streams. */
int vv_fsb_file_read(vv_fsb_file *file, void *output, unsigned requested,
                      unsigned *received);
int vv_fsb_file_close(vv_fsb_file *file);

#ifdef __cplusplus
}
#endif

#endif
