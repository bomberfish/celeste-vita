/* Try ordinary idle-provider unload from a separate kernel thread. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/threadmgr.h>
#include <taihen.h>
#include <stdint.h>

extern int module_get_export_func(SceUID, const char *, uint32_t, uint32_t, uintptr_t *);

static unsigned expected_nid, done;
static SceUID thread = -1;

static int reap(SceSize size, void *argument)
{
    (void) size;
    (void) argument;
    SceUID file = ksceIoOpen("ux0:data/Celeste/venezia-probe/provider-reap.log",
                             SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (file >= 0) {
        tai_module_info_t module = {.size = sizeof(module)};
        int queried = taiGetModuleInfoForKernel(KERNEL_PID, "VnzSession", &module);
        int (*access_level)(void) = NULL;
        int resolved = module_get_export_func(KERNEL_PID, "SceSysmem", TAI_ANY_LIBRARY,
                                              0x20009397, (uintptr_t *) &access_level);
        int level = resolved < 0 ? resolved : access_level();
        char line[224];
        int bytes = snprintf(line, sizeof(line),
            "KERNEL REAP process=%08x level=%08x level_function=%08x "
            "query=%08x nid=%08x expected=%08x\n",
            ksceKernelGetProcessId(), level, (unsigned) access_level,
            queried, module.module_nid, expected_nid);
        ksceIoWrite(file, line, bytes);
        int status = -1, unloaded = -1;
        if (!queried && expected_nid && module.module_nid == expected_nid) {
            // The provider's stop callback refuses any open or unresolved
            // session. Never bypass that refusal or unregister a library here.
            unloaded = ksceKernelStopUnloadModule(module.modid, 0, NULL, 0, NULL, &status);
            if ((unsigned) unloaded == 0x8002d015) {
                status = 0;
                unloaded = ksceKernelUnloadModule(module.modid, 0, NULL);
            }
        }
        bytes = snprintf(line, sizeof(line), "KERNEL REAP FINISHED unload=%08x stop=%08x\n",
                         unloaded, status);
        ksceIoWrite(file, line, bytes);
        ksceIoClose(file);
    }
    __atomic_store_n(&done, 1, __ATOMIC_RELEASE);
    return 0;
}

int module_start(SceSize size, const void *arguments)
{
    if (size != sizeof(expected_nid) || !arguments)
        return SCE_KERNEL_START_FAILED;
    memcpy(&expected_nid, arguments, sizeof(expected_nid));
    if (!expected_nid)
        return SCE_KERNEL_START_FAILED;
    thread = ksceKernelCreateThread("VnzIdleReap", reap, 0x10000100, 0x4000, 0, 0, NULL);
    if (thread < 0)
        return SCE_KERNEL_START_FAILED;
    if (ksceKernelStartThread(thread, 0, NULL) < 0) {
        int deleted = ksceKernelDeleteThread(thread);
        if (!deleted)
            thread = -1;
        return deleted < 0 ? SCE_KERNEL_START_SUCCESS : SCE_KERNEL_START_FAILED;
    }
    // Let the module loader return before the worker tries another unload.
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    if (!__atomic_load_n(&done, __ATOMIC_ACQUIRE))
        return SCE_KERNEL_STOP_CANCEL;
    if (thread >= 0) {
        if (ksceKernelWaitThreadEnd(thread, NULL, NULL) < 0 || ksceKernelDeleteThread(thread) < 0)
            return SCE_KERNEL_STOP_CANCEL;
        thread = -1;
    }
    return SCE_KERNEL_STOP_SUCCESS;
}
