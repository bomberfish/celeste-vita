/* File-system policy stays outside the portable decoder and container library. */
#define _POSIX_C_SOURCE 200809L
#include "bank_files.h"
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#ifdef VV_NATIVE_FMOD
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

typedef struct {
    char *path;
    int descriptor;
    uint64_t bytes;
    vv_fsb_bank *bank;
    _Atomic unsigned opens, reads, errors;
} BankEntry;

struct vv_probe_bank_files {
    BankEntry *entries;
    unsigned count;
    vv_fsb_job_fn execute;
    void *job_context;
    _Atomic unsigned live_files, pcm_bytes, peak_pcm_bytes;
};

typedef struct {
    vv_probe_bank_files *owner;
    BankEntry *entry;
    vv_fsb_file *pcm;
    unsigned position, pcm_bytes;
} BankFile;

static int source_open(const char *path, uint64_t *bytes)
{
#ifdef VV_NATIVE_FMOD
    SceIoStat info;
    if (sceIoGetstat(path, &info) < 0 || info.st_size < 0)
        return -1;
    int descriptor = sceIoOpen(path, SCE_O_RDONLY, 0);
#else
    struct stat info;
    if (stat(path, &info) || info.st_size < 0)
        return -1;
    int descriptor = open(path, O_RDONLY);
#endif
    *bytes = (uint64_t) info.st_size;
    return descriptor;
}

static void source_close(int descriptor)
{
    if (descriptor < 0)
        return;
#ifdef VV_NATIVE_FMOD
    sceIoClose(descriptor);
#else
    close(descriptor);
#endif
}

static int read_at(void *context, uint64_t offset, void *output, size_t bytes)
{
    const BankEntry *entry = context;
    if (offset > entry->bytes || bytes > entry->bytes - offset || offset > INT64_MAX)
        return VV_INVALID;
    unsigned char *destination = output;
    while (bytes) {
        unsigned chunk = bytes > INT_MAX ? INT_MAX : (unsigned) bytes;
#ifdef VV_NATIVE_FMOD
        int received = sceIoPread(entry->descriptor, destination, chunk, (SceOff) offset);
#else
        ssize_t received = pread(entry->descriptor, destination, chunk, (off_t) offset);
        if (received < 0 && errno == EINTR)
            continue;
#endif
        if (received <= 0)
            return VV_INVALID;
        destination += received;
        offset += received;
        bytes -= received;
    }
    return VV_OK;
}

vv_probe_bank_files *vv_probe_bank_files_open(const vv_probe_bank_path *paths,
                                              unsigned count,
                                              const vv_fsb_layout_options *options,
                                              vv_fsb_setup_fn setup, void *setup_context,
                                              vv_fsb_job_fn execute, void *job_context)
{
    if (!paths || !count || count > 256 || !options || !setup || !execute)
        return NULL;
    vv_probe_bank_files *files = calloc(1, sizeof(*files));
    if (!files)
        return NULL;
    files->entries = calloc(count, sizeof(*files->entries));
    if (!files->entries) {
        free(files);
        return NULL;
    }
    files->count = count;
    files->execute = execute;
    files->job_context = job_context;
    for (unsigned i = 0; i < count; ++i)
        files->entries[i].descriptor = -1;
    for (unsigned i = 0; i < count; ++i) {
        BankEntry *entry = &files->entries[i];
        if (!paths[i].path)
            goto failed;
        for (unsigned j = 0; j < i; ++j) {
            if (!strcmp(paths[i].path, files->entries[j].path))
                goto failed;
        }
        entry->path = strdup(paths[i].path);
        if (!entry->path)
            goto failed;
        entry->descriptor = source_open(entry->path, &entry->bytes);
        if (entry->descriptor < 0 || entry->bytes > UINT32_MAX)
            goto failed;
        if (paths[i].virtual_pcm) {
            vv_fsb_layout_options bank_options = *options;
            bank_options.force_streaming = paths[i].force_streaming;
            entry->bank = vv_fsb_bank_open(read_at, entry, entry->bytes, 0xb8,
                                           &bank_options, setup, setup_context);
            if (!entry->bank)
                goto failed;
        }
    }
    return files;

failed:
    vv_probe_bank_files_close(files, NULL);
    return NULL;
}

static void record_pcm(BankFile *file)
{
    unsigned now = vv_fsb_file_pcm_bytes(file->pcm);
    unsigned total;
    if (now >= file->pcm_bytes)
        total = atomic_fetch_add(&file->owner->pcm_bytes, now - file->pcm_bytes) + now - file->pcm_bytes;
    else
        total = atomic_fetch_sub(&file->owner->pcm_bytes, file->pcm_bytes - now) - (file->pcm_bytes - now);
    file->pcm_bytes = now;
    unsigned peak = atomic_load(&file->owner->peak_pcm_bytes);
    while (total > peak && !atomic_compare_exchange_weak(&file->owner->peak_pcm_bytes, &peak, total))
        ;
}

FMOD_RESULT vv_probe_bank_open(vv_probe_bank_files *files, const char *name,
                               unsigned *bytes, void **handle)
{
    if (!files || !name || !bytes || !handle)
        return FMOD_ERR_INVALID_PARAM;
    *bytes = 0;
    *handle = NULL;
    BankEntry *entry = NULL;
    for (unsigned i = 0; i < files->count; ++i) {
        if (!strcmp(name, files->entries[i].path)) {
            entry = &files->entries[i];
            break;
        }
    }
    if (!entry)
        return FMOD_ERR_FILE_NOTFOUND;
    BankFile *file = calloc(1, sizeof(*file));
    if (!file)
        return FMOD_ERR_MEMORY;
    file->owner = files;
    file->entry = entry;
    if (entry->bank) {
        const vv_fsb_layout *layout = vv_fsb_bank_layout(entry->bank);
        file->pcm = vv_fsb_file_open(layout, vv_fsb_bank_resolve, entry->bank,
                                     files->execute, files->job_context);
        if (!file->pcm) {
            free(file);
            return FMOD_ERR_MEMORY;
        }
        *bytes = layout->file_bytes;
    } else {
        *bytes = (unsigned) entry->bytes;
    }
    atomic_fetch_add(&entry->opens, 1);
    atomic_fetch_add(&files->live_files, 1);
    *handle = file;
    return FMOD_OK;
}

FMOD_RESULT vv_probe_bank_close(void *handle)
{
    BankFile *file = handle;
    if (!file)
        return FMOD_ERR_INVALID_PARAM;
    int result = vv_fsb_file_close(file->pcm);
    if (result)
        atomic_fetch_add(&file->entry->errors, 1);
    atomic_fetch_sub(&file->owner->pcm_bytes, file->pcm_bytes);
    atomic_fetch_sub(&file->owner->live_files, 1);
    free(file);
    return result ? FMOD_ERR_FILE_BAD : FMOD_OK;
}

FMOD_RESULT vv_probe_bank_read(void *handle, void *output, unsigned requested,
                               unsigned *received)
{
    BankFile *file = handle;
    if (received)
        *received = 0;
    if (!file || !received || (!output && requested))
        return FMOD_ERR_INVALID_PARAM;
    atomic_fetch_add(&file->entry->reads, 1);
    int result;
    if (file->pcm) {
        result = vv_fsb_file_read(file->pcm, output, requested, received);
        record_pcm(file);
    } else {
        unsigned available = (unsigned) file->entry->bytes - file->position;
        unsigned bytes = requested < available ? requested : available;
        result = read_at(file->entry, file->position, output, bytes);
        if (!result) {
            file->position += bytes;
            *received = bytes;
        }
    }
    if (result) {
        atomic_fetch_add(&file->entry->errors, 1);
        return FMOD_ERR_FILE_BAD;
    }
    return *received == requested ? FMOD_OK : FMOD_ERR_FILE_EOF;
}

FMOD_RESULT vv_probe_bank_seek(void *handle, unsigned position)
{
    BankFile *file = handle;
    if (!file)
        return FMOD_ERR_INVALID_PARAM;
    if (file->pcm)
        return vv_fsb_file_seek(file->pcm, position) ? FMOD_ERR_FILE_COULDNOTSEEK : FMOD_OK;
    if (position > file->entry->bytes)
        return FMOD_ERR_FILE_COULDNOTSEEK;
    file->position = position;
    return FMOD_OK;
}

int vv_probe_bank_location(void *handle, unsigned *bank, unsigned *position,
                           unsigned *sample)
{
    const BankFile *file = handle;
    if (!file || !bank || !position || !sample)
        return -1;
    *bank = (unsigned) (file->entry - file->owner->entries);
    *position = file->pcm ? vv_fsb_file_position(file->pcm) : file->position;
    *sample = UINT_MAX;
    if (file->entry->bank) {
        const vv_fsb_layout *layout = vv_fsb_bank_layout(file->entry->bank);
        unsigned first = 0, end = layout->count;
        while (first < end) {
            unsigned middle = first + (end - first) / 2;
            if (layout->samples[middle].offset <= *position)
                first = middle + 1;
            else
                end = middle;
        }
        if (first && *position - layout->samples[first - 1].offset <
                     layout->samples[first - 1].bytes)
            *sample = first - 1;
    }
    return 0;
}

int vv_probe_bank_files_close(vv_probe_bank_files *files, FILE *log)
{
    if (!files)
        return 0;
    unsigned live = atomic_load(&files->live_files);
    if (log)
        fprintf(log, "bank registry files=%u live=%u pcm=%u peak_pcm=%u\n", files->count,
                live, atomic_load(&files->pcm_bytes), atomic_load(&files->peak_pcm_bytes));
    if (live)
        return -1;
    int result = 0;
    for (unsigned i = 0; i < files->count; ++i) {
        BankEntry *entry = &files->entries[i];
        unsigned errors = atomic_load(&entry->errors);
        const vv_fsb_layout *layout = vv_fsb_bank_layout(entry->bank);
        if (log)
            fprintf(log, "bank path=%s virtual=%d opens=%u reads=%u errors=%u metadata=%u profiles=%u\n",
                    entry->path ? entry->path : "(unopened)", entry->bank != NULL,
                    atomic_load(&entry->opens), atomic_load(&entry->reads), errors,
                    layout ? layout->prefix_bytes + layout->tail_bytes : 0,
                    vv_fsb_bank_profiles(entry->bank));
        result |= errors != 0;
        vv_fsb_bank_close(entry->bank);
        source_close(entry->descriptor);
        free(entry->path);
    }
    free(files->entries);
    free(files);
    return result;
}
