#ifndef VV_STUDIO_VIRTUAL_PROBE_H
#define VV_STUDIO_VIRTUAL_PROBE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "bounded_fixture.h"
#include "vnz_vorbis_index.h"
#include "vnz_vorbis_layout.h"

/* Test-only hook: consumes one trusted VVP fixture synchronously. The caller
 * owns both buffers until this returns. A NULL hook uses the local decoder. */
typedef int (*vv_probe_decode_fn)(const unsigned char *fixture, size_t bytes,
                                 int16_t *pcm, unsigned frames, unsigned channels);
typedef int (*vv_probe_setup_fn)(uint32_t crc, const unsigned char **packet, size_t *bytes);

void vv_studio_virtual_probe_decoder(vv_probe_decode_fn decode);
void vv_studio_virtual_probe_jobs(vv_probe_job_fn execute);
void vv_studio_virtual_probe_setups(vv_probe_setup_fn lookup);
void vv_studio_virtual_probe_index(const vv_fsb_index *index);
void vv_studio_virtual_probe_layout(const vv_fsb_layout *layout);
vv_fsb_index *vv_probe_index_open_file(const char *path, FILE **source);
int vv_probe_layout_open_file(FILE *source, const vv_fsb_index *index,
                              const vv_fsb_layout_options *options, vv_fsb_layout *layout);
void vv_studio_virtual_probe_logs(FILE *log, FILE *errors);
int vv_studio_virtual_probe(int argc, char **argv);

#ifdef VV_BANK_REGISTRY
#include "bank_files.h"
void vv_studio_virtual_probe_registry(vv_probe_bank_files *files);
void vv_studio_virtual_probe_banks(const char *const *names, unsigned count);
#endif

#endif
