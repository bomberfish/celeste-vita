/* Per-file ownership shared by container adapters, without FMOD or Vita state. */
#include "vnz_vorbis_file.h"
#include <stdlib.h>

struct vv_fsb_file {
    vv_fsb_view view;
    vv_fsb_stream *stream;
    vv_fsb_sample_fn resolve;
    vv_fsb_job_fn execute;
    void *sample_context, *job_context;
    unsigned sample;
    int failed;
};

static int sample_window(void *context, unsigned sample, unsigned offset,
                          const unsigned char **data, unsigned *available)
{
    vv_fsb_file *file = context;
    if (file->failed)
        return file->failed;
    if (!file->stream || file->sample != sample) {
        int result = vv_fsb_stream_close(file->stream);
        file->stream = NULL;
        if (result) {
            /* The remote handle may still exist after a transport failure. */
            file->failed = result;
            return result;
        }
        vv_fsb_source source = {0};
        const unsigned char *setup = NULL;
        size_t setup_bytes = 0;
        result = file->resolve(file->sample_context, sample, &source, &setup, &setup_bytes);
        if (result)
            return result;
        const vv_pcm_sample *expected = &file->view.layout->samples[sample];
        if (!setup || !setup_bytes || source.frames != expected->frames ||
            source.channels != expected->channels)
            return VV_INVALID;
        file->stream = vv_fsb_stream_open(&source, setup, setup_bytes,
                                          file->execute, file->job_context);
        if (!file->stream)
            return VV_BAD_PACKET;
        file->sample = sample;
    }
    return vv_fsb_stream_window(file->stream, offset, data, available);
}

vv_fsb_file *vv_fsb_file_open(const vv_fsb_layout *layout,
                             vv_fsb_sample_fn resolve, void *sample_context,
                             vv_fsb_job_fn execute, void *job_context)
{
    if (!resolve || !execute)
        return NULL;
    vv_fsb_file *file = calloc(1, sizeof(*file));
    if (!file)
        return NULL;
    if (vv_fsb_view_init(&file->view, layout, sample_window, file)) {
        free(file);
        return NULL;
    }
    file->resolve = resolve;
    file->execute = execute;
    file->sample_context = sample_context;
    file->job_context = job_context;
    return file;
}

int vv_fsb_file_seek(vv_fsb_file *file, uint32_t position)
{
    if (!file)
        return VV_INVALID;
    return file->failed ? file->failed : vv_fsb_view_seek(&file->view, position);
}

uint32_t vv_fsb_file_position(const vv_fsb_file *file)
{
    return file ? file->view.position : 0;
}

unsigned vv_fsb_file_pcm_bytes(const vv_fsb_file *file)
{
    return file && file->stream ? VV_FSB_PCM_CACHE_BYTES : 0;
}

int vv_fsb_file_read(vv_fsb_file *file, void *output, unsigned requested,
                      unsigned *received)
{
    if (received)
        *received = 0;
    if (!file)
        return VV_INVALID;
    return file->failed ? file->failed : vv_fsb_view_read(&file->view, output, requested, received);
}

int vv_fsb_file_close(vv_fsb_file *file)
{
    if (!file)
        return VV_OK;
    int result = vv_fsb_stream_close(file->stream);
    if (!result)
        result = file->failed;
    free(file);
    return result;
}
