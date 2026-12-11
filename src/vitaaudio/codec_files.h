#ifndef CODEC_FILES_H
#define CODEC_FILES_H

#include "fmod.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Original files only. Decoder clones never share FMOD's read cursor. */
int codec_files_start(FMOD_SYSTEM *system);
int codec_files_clone(const char *path, int *descriptor, unsigned *bytes);
int codec_files_read(int descriptor, uint64_t offset, void *data, size_t bytes);
int codec_files_close(int *descriptor);
int codec_files_finish(FILE *log);

#endif
