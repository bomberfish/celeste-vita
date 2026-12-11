/* Remove an idle probe provider after its client process has exited. This
 * must never be used to recover an unresolved decoder or kernel call. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <taihen.h>
#include <stdint.h>

extern int module_get_export_func(SceUID, const char *, uint32_t, uint32_t, uintptr_t *);
/* VitaSDK retains the older spelling for NID 0x0975b104. */
extern int ksceKernelReleaseLibary(const void *libent);

int module_start(SceSize size, const void *arguments)
{
    SceUID log = ksceIoOpen("ux0:data/Celeste/venezia-probe/reap.log",
                           SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (log < 0)
        return SCE_KERNEL_START_FAILED;
    uint32_t expected = 0;
    if (size == sizeof(expected) && arguments)
        memcpy(&expected, arguments, sizeof(expected));
    tai_module_info_t module = { .size = sizeof(module) };
    int result = taiGetModuleInfoForKernel(KERNEL_PID, "VnzSession", &module);
    char line[160];
    int length = snprintf(line, sizeof(line), "provider query=%08x nid=%08x expected=%08x\n",
                          result, module.module_nid, expected);
    ksceIoWrite(log, line, length);
    if (result >= 0 && expected && module.module_nid == expected) {
        SceUID libraries[8];
        SceSize count = 8;
        int (*list_libraries)(SceUID, SceUID, SceUID *, SceSize *) = NULL;
        int (*library_info)(SceUID, SceUID, SceKernelModuleLibraryInfo *) = NULL;
        int resolved = module_get_export_func(KERNEL_PID, "SceKernelModulemgr", TAI_ANY_LIBRARY,
                                              0x7e3f9f55, (uintptr_t *) &list_libraries);
        resolved |= module_get_export_func(KERNEL_PID, "SceKernelModulemgr", TAI_ANY_LIBRARY,
                                            0xb54482af, (uintptr_t *) &library_info);
        int listed = resolved < 0 ? resolved : list_libraries(KERNEL_PID, module.modid, libraries, &count);
        length = snprintf(line, sizeof(line), "export list=%08x count=%u\n", listed, count);
        ksceIoWrite(log, line, length);
        if (!listed && count <= 8) {
            for (unsigned i = 0; i < count; ++i) {
                SceKernelModuleLibraryInfo info = { .size = sizeof(info) };
                int queried = library_info(KERNEL_PID, libraries[i], &info);
                length = snprintf(line, sizeof(line),
                                  "library=%08x query=%08x nid=%08x flags=%04x imported=%u\n",
                                  libraries[i], queried, info.libnid, info.flags, info.number_of_imported);
                ksceIoWrite(log, line, length);
                if (!queried && info.libnid == 0xb7694d47 && !info.number_of_imported) {
                    for (uintptr_t cursor = module.exports_start; cursor < module.exports_end;) {
                        const uint16_t *header = (const void *) cursor;
                        const uint32_t *words = (const void *) cursor;
                        if (header[0] != 0x20 || module.exports_end - cursor < 0x20)
                            break;
                        if (words[4] == info.libnid) {
                            int released = ksceKernelReleaseLibary((const void *) cursor);
                            length = snprintf(line, sizeof(line), "idle library unregister=%08x\n", released);
                            ksceIoWrite(log, line, length);
                            break;
                        }
                        cursor += header[0];
                    }
                }
            }
        }
        int status = 0;
        result = ksceKernelStopUnloadModule(module.modid, 0, NULL, 0, NULL, &status);
        if ((unsigned) result == 0x8002d015) {
            /* A previous stop may have succeeded before unload was refused. */
            result = ksceKernelUnloadModule(module.modid, 0, NULL);
        }
        length = snprintf(line, sizeof(line), "provider unload=%08x stop=%08x\n", result, status);
        ksceIoWrite(log, line, length);
        if (!result && !status) {
            static const char passed[] = "REAP PASSED\n";
            ksceIoWrite(log, passed, sizeof(passed) - 1);
        }
    }
    ksceIoClose(log);
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    return SCE_KERNEL_STOP_SUCCESS;
}
