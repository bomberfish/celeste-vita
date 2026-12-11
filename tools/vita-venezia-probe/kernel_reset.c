/* Paired reset control from a kernel worker. No decoder, mapping or patch. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/processmgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/threadmgr.h>
#include <taihen.h>
#include <stdarg.h>
#include <stdint.h>

extern int module_get_offset(SceUID, SceUID, int, size_t, uintptr_t *);

static SceUID worker = -1, log_fd = -1;
static int completed;
static int codec_key;
static int (*event_handler)(int, int, void *, void *);

static void note(const char *format, ...)
{
    char line[256];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (length > 0 && (unsigned) length < sizeof(line)) {
        ksceIoWrite(log_fd, line, length);
        ksceIoWrite(log_fd, "\n", 1);
    }
}

static int run(SceSize size, void *arguments)
{
    (void) size;
    (void) arguments;
    SceUID process = ksceKernelGetProcessId();
    void *storage = NULL;
    int queried = ksceKernelGetProcessLocalStorageAddrForPid(process, codec_key, &storage, 0);
    note("KERNEL RESET process=%08x thread=%08x pls=%08x address=%08x; no media allocation",
         process, ksceKernelGetThreadId(), queried, (unsigned) storage);
    if (process != KERNEL_PID || queried || !storage)
        goto failed;

    const volatile uint32_t *words = storage;
    if (words[0x44 / 4] || words[0x4c / 4]) {
        note("Kernel codec storage is busy before control");
        goto failed;
    }
    const unsigned events[] = {0x200, 0x400e, 0x1000e};
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (unsigned phase = 0; phase < 3; ++phase) {
            int result = event_handler(phase == 2, events[phase], NULL, NULL);
            if (!result && phase == 0) {
                // Preparation prevents new kernel requests. Existing requests
                // must drain through the wrapper's normal readiness predicate.
                unsigned polls = 0;
                int ready;
                do {
                    ready = event_handler(0, 0x402, NULL, NULL);
                    if (ready != -1)
                        break;
                    if (ksceKernelDelayThread(1000) < 0)
                        goto failed;
                } while (++polls < 5000);
                note("kernel quiescence pass=%u polls=%u ready=%08x", pass, polls, ready);
                if (ready)
                    goto failed;
            }
            note("kernel reset pass=%u phase=%u event=%08x result=%08x media44=%u preparing4c=%u",
                 pass, phase, events[phase], result, words[0x44 / 4], words[0x4c / 4]);
            if (result || words[0x44 / 4] || words[0x4c / 4] != (phase != 2))
                goto failed;
        }
    }
    note("KERNEL RESET FINISHED result=0; no decoder, mapping or firmware patch");
    ksceIoClose(log_fd);
    log_fd = -1;
    __atomic_store_n(&completed, 1, __ATOMIC_RELEASE);
    return 0;

failed:
    note("RECOVERY REQUIRED: kernel reset control; retaining worker/module");
    ksceIoClose(log_fd);
    log_fd = -1;
    for (;;)
        ksceKernelDelayThread(1000000);
}

int module_start(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    tai_module_info_t wrapper = {.size = sizeof(wrapper)};
    tai_module_info_t avcodec = {.size = sizeof(avcodec)};
    uintptr_t key_address = 0;
    if (taiGetModuleInfoForKernel(KERNEL_PID, "SceCodecEngineWrapper", &wrapper) < 0 ||
        taiGetModuleInfoForKernel(KERNEL_PID, "SceAvcodec", &avcodec) < 0 ||
        wrapper.module_nid != 0xc79aa393 || avcodec.module_nid != 0xf180f731 ||
        module_get_offset(KERNEL_PID, wrapper.modid, 1, 0, &key_address) < 0 ||
        module_get_offset(KERNEL_PID, wrapper.modid, 0, 0x8d, (uintptr_t *) &event_handler) < 0)
        return SCE_KERNEL_START_FAILED;
    codec_key = *(const int *) key_address;
    log_fd = ksceIoOpen("ux0:data/Celeste/venezia-probe/kernel-reset.log",
                        SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (log_fd < 0)
        return SCE_KERNEL_START_FAILED;
    worker = ksceKernelCreateThread("VnzKernelReset", run, 0x10000100, 0x8000, 0, 0, NULL);
    if (worker < 0 || ksceKernelStartThread(worker, 0, NULL) < 0) {
        if (worker >= 0)
            ksceKernelDeleteThread(worker);
        ksceIoClose(log_fd);
        worker = log_fd = -1;
        return SCE_KERNEL_START_FAILED;
    }
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    if (!__atomic_load_n(&completed, __ATOMIC_ACQUIRE) || worker < 0)
        return SCE_KERNEL_STOP_CANCEL;
    if (ksceKernelWaitThreadEnd(worker, NULL, NULL) < 0 || ksceKernelDeleteThread(worker) < 0)
        return SCE_KERNEL_STOP_CANCEL;
    worker = -1;
    return SCE_KERNEL_STOP_SUCCESS;
}
