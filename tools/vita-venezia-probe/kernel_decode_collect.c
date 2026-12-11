/* Reap only a completed independent worker after its launching app is gone. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <taihen.h>

int module_start(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    SceUID file = ksceIoOpen("ux0:data/Celeste/venezia-probe/kernel-decode-collect.log",
                             SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (file < 0)
        return SCE_KERNEL_START_FAILED;
    tai_module_info_t module = {.size = sizeof(module)};
    int queried = taiGetModuleInfoForKernel(KERNEL_PID, "VnzKernelDecode", &module);
    int status = -1;
    int unloaded = queried < 0 ? queried :
        ksceKernelStopUnloadModule(module.modid, 0, NULL, 0, NULL, &status);
    char line[160];
    int bytes = snprintf(line, sizeof(line),
        "KERNEL DECODE COLLECT query=%08x unload=%08x stop=%08x\n", queried, unloaded, status);
    ksceIoWrite(file, line, bytes);
    ksceIoClose(file);
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    return SCE_KERNEL_STOP_SUCCESS;
}
