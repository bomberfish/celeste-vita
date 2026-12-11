/* FMOD owns each callback handle. A decoder clones the underlying file before
 * starting its producer, then closes that clone only after the producer joins. */
#include "codec_files.h"
#include "codec_timing.h"
#include <vitasdk.h>
#include <stdatomic.h>
#include <string.h>

#define FILE_SLOTS 128u
#define PATH_BYTES 256u

typedef struct {
    int active, descriptor;
    unsigned bytes, position;
    char path[PATH_BYTES];
} BankFile;

static BankFile files[FILE_SLOTS];
static SceUID gate = -1;
static unsigned opened, closed;
static _Atomic unsigned clones, clone_closes, clone_reads, clone_errors;

extern FMOD_RESULT fmodreal_FMOD_System_SetFileSystem(
    FMOD_SYSTEM *, FMOD_FILE_OPENCALLBACK, FMOD_FILE_CLOSECALLBACK,
    FMOD_FILE_READCALLBACK, FMOD_FILE_SEEKCALLBACK, FMOD_FILE_ASYNCREADCALLBACK,
    FMOD_FILE_ASYNCCANCELCALLBACK, int);

static int lock(void)
{
    if (gate < 0)
        return -1;
    unsigned timing_phase = codec_timing_phase();
    uint64_t began = sceKernelGetSystemTimeWide();
    int result;
    do {
        result = sceKernelWaitSema(gate, 1, NULL);
    } while ((unsigned) result == 0x8002802d);
    codec_timing_record(CODEC_TIME_FILE_GATE, timing_phase,
                        sceKernelGetSystemTimeWide() - began);
    return result;
}

static void unlock(void)
{
    sceKernelSignalSema(gate, 1);
}

static BankFile *find(uintptr_t handle)
{
    for (unsigned i = 0; i < FILE_SLOTS; ++i) {
        if ((uintptr_t) &files[i] == handle && files[i].active)
            return &files[i];
    }
    return NULL;
}

static FMOD_RESULT file_open(const char *path, unsigned *bytes, void **handle, void *user)
{
    (void) user;
    if (!path || !bytes || !handle || strlen(path) >= PATH_BYTES)
        return FMOD_ERR_INVALID_PARAM;
    *handle = NULL;
    *bytes = 0;
    SceIoStat status;
    if (sceIoGetstat(path, &status) < 0 || status.st_size < 0 || status.st_size > UINT32_MAX)
        return FMOD_ERR_FILE_NOTFOUND;
    int descriptor = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (descriptor < 0)
        return FMOD_ERR_FILE_NOTFOUND;
    if (lock()) {
        sceIoClose(descriptor);
        return FMOD_ERR_INTERNAL;
    }
    for (unsigned i = 0; i < FILE_SLOTS; ++i) {
        BankFile *file = &files[i];
        if (file->active)
            continue;
        file->descriptor = descriptor;
        file->bytes = (unsigned) status.st_size;
        file->position = 0;
        memcpy(file->path, path, strlen(path) + 1);
        file->active = 1;
        ++opened;
        *handle = file;
        *bytes = file->bytes;
        unlock();
        return FMOD_OK;
    }
    unlock();
    sceIoClose(descriptor);
    return FMOD_ERR_MEMORY;
}

static FMOD_RESULT file_close(void *handle, void *user)
{
    (void) user;
    if (lock())
        return FMOD_ERR_INTERNAL;
    BankFile *file = find((uintptr_t) handle);
    int result = file ? sceIoClose(file->descriptor) : -1;
    if (result >= 0) {
        file->active = 0;
        ++closed;
    }
    unlock();
    return result < 0 ? FMOD_ERR_FILE_BAD : FMOD_OK;
}

static FMOD_RESULT file_read(void *handle, void *data, unsigned requested,
                             unsigned *received, void *user)
{
    (void) user;
    if (!data || !received)
        return FMOD_ERR_INVALID_PARAM;
    *received = 0;
    if (lock())
        return FMOD_ERR_INTERNAL;
    BankFile *file = find((uintptr_t) handle);
    FMOD_RESULT result = FMOD_ERR_FILE_BAD;
    if (file) {
        unsigned count = file->bytes - file->position;
        if (count > requested)
            count = requested;
        unsigned timing_phase = codec_timing_phase();
        uint64_t began = sceKernelGetSystemTimeWide();
        int read = count ? sceIoPread(file->descriptor, data, count, file->position) : 0;
        codec_timing_record(CODEC_TIME_NATIVE_FILE, timing_phase,
                            sceKernelGetSystemTimeWide() - began);
        if (read >= 0) {
            *received = (unsigned) read;
            file->position += (unsigned) read;
            result = (unsigned) read == requested ? FMOD_OK : FMOD_ERR_FILE_EOF;
        }
    }
    unlock();
    return result;
}

static FMOD_RESULT file_seek(void *handle, unsigned position, void *user)
{
    (void) user;
    if (lock())
        return FMOD_ERR_INTERNAL;
    BankFile *file = find((uintptr_t) handle);
    FMOD_RESULT result = FMOD_ERR_FILE_COULDNOTSEEK;
    if (file && position <= file->bytes) {
        file->position = position;
        result = FMOD_OK;
    }
    unlock();
    return result;
}

int codec_files_start(FMOD_SYSTEM *system)
{
    if (gate >= 0)
        return -1;
    gate = sceKernelCreateSema("VvBankFiles", 0, 1, 1, NULL);
    if (gate < 0)
        return -1;
    int result = fmodreal_FMOD_System_SetFileSystem(system, file_open, file_close,
        file_read, file_seek, NULL, NULL, 2048);
    if (result) {
        sceKernelDeleteSema(gate);
        gate = -1;
    }
    return result;
}

int codec_files_clone(const char *path, int *descriptor, unsigned *bytes)
{
    if (!path || !descriptor || !bytes || *descriptor >= 0 ||
            strnlen(path, PATH_BYTES) == PATH_BYTES || lock())
        return -1;
    BankFile *file = NULL;
    for (unsigned i = 0; i < FILE_SLOTS; ++i) {
        if (files[i].active && !strcmp(files[i].path, path)) {
            file = &files[i];
            break;
        }
    }
    int cloned = file ? sceIoOpen(file->path, SCE_O_RDONLY, 0) : -1;
    if (cloned >= 0) {
        *descriptor = cloned;
        *bytes = file->bytes;
        ++clones;
    }
    unlock();
    return cloned < 0 ? -1 : 0;
}

int codec_files_read(int descriptor, uint64_t offset, void *data, size_t bytes)
{
    if (descriptor < 0 || offset > UINT32_MAX || bytes > INT32_MAX ||
            bytes > UINT32_MAX - offset || (!data && bytes))
        return -1;
    unsigned timing_phase = codec_timing_phase();
    uint64_t began = sceKernelGetSystemTimeWide();
    int result = sceIoPread(descriptor, data, (unsigned) bytes, offset);
    codec_timing_record(CODEC_TIME_CLONE_FILE, timing_phase,
                        sceKernelGetSystemTimeWide() - began);
    ++clone_reads;
    if (result < 0 || (size_t) result != bytes) {
        ++clone_errors;
        return -1;
    }
    return 0;
}

int codec_files_close(int *descriptor)
{
    if (!descriptor || *descriptor < 0)
        return 0;
    if (sceIoClose(*descriptor) < 0) {
        ++clone_errors;
        return -1;
    }
    *descriptor = -1;
    ++clone_closes;
    return 0;
}

int codec_files_finish(FILE *log)
{
    fprintf(log, "CODEC FILES opens=%u closes=%u clones=%u clone_closes=%u "
            "reads=%u errors=%u\n", opened, closed, (unsigned) clones,
            (unsigned) clone_closes, (unsigned) clone_reads, (unsigned) clone_errors);
    if (opened != closed || clones != clone_closes || clone_errors)
        return -1;
    if (gate >= 0 && sceKernelDeleteSema(gate))
        return -1;
    gate = -1;
    return 0;
}
