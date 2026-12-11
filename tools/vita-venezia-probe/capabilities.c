/* Read-only preflight for firmware-specific Venezia entry points. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/sysmem.h>
#include <taihen.h>
#include <stdarg.h>
#include <stdint.h>

extern int module_get_offset(SceUID pid, SceUID module, int segment,
                             size_t offset, uintptr_t *address);

#define LOG_PATH "ux0:data/Celeste/venezia-probe/capabilities.log"

static SceUID log_fd;

static void note(const char *format, ...)
{
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (length > 0) {
        if ((unsigned) length >= sizeof(line))
            length = sizeof(line) - 1;
        ksceIoWrite(log_fd, line, length);
        ksceIoWrite(log_fd, "\n", 1);
    }
}

static void inspect(const char *name, unsigned offset, unsigned length,
                    const char *output)
{
    tai_module_info_t tai = { .size = sizeof(tai) };
    int result = taiGetModuleInfoForKernel(KERNEL_PID, name, &tai);
    note("module=%s query=%08x nid=%08x", name, result, tai.module_nid);
    if (result < 0)
        return;
    uintptr_t start = 0, end = 0;
    result = module_get_offset(KERNEL_PID, tai.modid, 0, offset, &start);
    result |= module_get_offset(KERNEL_PID, tai.modid, 0, offset + length, &end);
    note("offset=%x length=%x bounds=%08x start=%08x", offset, length,
         result, (unsigned) start);
    if (result < 0 || end - start != length)
        return;
    if (!strcmp(name, "SceCodecEngineWrapper")) {
        for (uintptr_t current = tai.imports_start; current < tai.imports_end;) {
            const unsigned short *header = (void *) current;
            const uint32_t *words = (void *) current;
            unsigned bytes = header[0];
            if (bytes != 0x24 && bytes != 0x34)
                break;
            unsigned index = bytes == 0x34 ? 7 : 5;
            const uint32_t *nids = (void *) words[index];
            const uintptr_t *entries = (void *) words[index + 1];
            for (unsigned i = 0; i < header[3]; ++i) {
                unsigned stub = entries[i] - start;
                if (stub == 0x19e0 || stub == 0x19f0 || stub == 0x16d0 || stub == 0x1690)
                    note("import stub=%x nid=%08x", stub, nids[i]);
            }
            current += bytes;
        }
    }
    SceUID fd = ksceIoOpen(output, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (fd >= 0) {
        note("dump=%d", ksceIoWrite(fd, (void *) start, length));
        ksceIoClose(fd);
    }
}

int module_start(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    log_fd = ksceIoOpen(LOG_PATH, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (log_fd < 0)
        return SCE_KERNEL_START_FAILED;

    inspect("SceCodecEngineWrapper", 0, 0x17000,
            "ux0:data/Celeste/venezia-probe/wrapper-text.bin");
    inspect("SceAvcodec", 0, 0x9000,
            "ux0:data/Celeste/venezia-probe/avcodec-text.bin");
    uintptr_t physical = 0;
    int mapped = ksceKernelGetPaddr((void *) 0x28200000, &physical);
    note("image mapping=%08x physical=%08x", mapped, (unsigned) physical);
    if (mapped >= 0 && (unsigned) physical == 0x40800000) {
        SceUID image = ksceIoOpen("ux0:data/Celeste/venezia-probe/mep-image.bin",
                                 SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
        if (image >= 0) {
            note("image dump=%d", ksceIoWrite(image, (void *) 0x28200000, 0x100000));
            ksceIoClose(image);
        }
    }
    note("CAPABILITIES FINISHED; no hooks or patches installed");
    ksceIoClose(log_fd);
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    return SCE_KERNEL_STOP_SUCCESS;
}
