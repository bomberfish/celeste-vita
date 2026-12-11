#ifndef VV_PROBE_BANK_FILES_H
#define VV_PROBE_BANK_FILES_H

#include "fmod.h"
#include "vnz_vorbis_bank.h"
#include <stdio.h>

typedef struct vv_probe_bank_files vv_probe_bank_files;
typedef struct {
    const char *path;
    int virtual_pcm;
    int force_streaming;
} vv_probe_bank_path;

/* Experimental FMOD binding. Prepare every path before installing callbacks;
 * the registry stays immutable until FMOD release has joined all callbacks. */
vv_probe_bank_files *vv_probe_bank_files_open(const vv_probe_bank_path *paths,
                                              unsigned count,
                                              const vv_fsb_layout_options *options,
                                              vv_fsb_setup_fn setup, void *setup_context,
                                              vv_fsb_job_fn execute, void *job_context);
int vv_probe_bank_files_close(vv_probe_bank_files *files, FILE *log);

/* The open callback's caller supplies its registry, avoiding a process-global
 * binding in this helper. Other callbacks recover it from their file handle. */
FMOD_RESULT vv_probe_bank_open(vv_probe_bank_files *files, const char *name,
                               unsigned *bytes, void **handle);
FMOD_RESULT vv_probe_bank_close(void *handle);
FMOD_RESULT vv_probe_bank_read(void *handle, void *output, unsigned requested,
                               unsigned *received);
FMOD_RESULT vv_probe_bank_seek(void *handle, unsigned position);

/* Read-only location for probe diagnostics. Metadata and padding have no sample. */
int vv_probe_bank_location(void *handle, unsigned *bank, unsigned *position,
                           unsigned *sample);

#endif
