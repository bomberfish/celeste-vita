/* Read provider metadata without registering, releasing or patching a library. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <taihen.h>
#include <stdarg.h>
#include <stdint.h>

extern int module_get_export_func(SceUID, const char *, uint32_t, uint32_t, uintptr_t *);
extern int module_get_offset(SceUID, SceUID, int, size_t, uintptr_t *);

static SceUID log_fd = -1;

static void note(const char *format, ...)
{
    char line[256];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (length <= 0)
        return;
    if ((unsigned) length >= sizeof(line))
        length = sizeof(line) - 1;
    ksceIoWrite(log_fd, line, length);
    ksceIoWrite(log_fd, "\n", 1);
}

static int contains(SceUID module, uintptr_t address, unsigned bytes)
{
    for (unsigned i = 0; i < 4; ++i) {
        uintptr_t base = 0, end = 0;
        if (module_get_offset(KERNEL_PID, module, i, 0, &base) < 0 || address < base)
            continue;
        unsigned offset = address - base;
        if (bytes <= UINT32_MAX - offset &&
            module_get_offset(KERNEL_PID, module, i, offset + bytes, &end) == 0 &&
            end - address == bytes)
            return 1;
    }
    return 0;
}

static void describe_manager_symbols(const tai_module_info_t *manager, uintptr_t base)
{
    for (uintptr_t cursor = manager->imports_start; cursor < manager->imports_end;) {
        if (!contains(manager->modid, cursor, 0x24))
            break;
        const uint16_t *header = (const void *) cursor;
        const uint32_t *words = (const void *) cursor;
        unsigned size = header[0];
        if ((size != 0x24 && size != 0x34) || size > manager->imports_end - cursor ||
            !contains(manager->modid, cursor, size))
            break;
        unsigned index = size == 0x34 ? 7 : 5;
        const uint32_t *nids = (const void *) words[index];
        const uintptr_t *entries = (const void *) words[index + 1];
        unsigned count = header[3];
        if (contains(manager->modid, (uintptr_t) nids, count * 4) &&
            contains(manager->modid, (uintptr_t) entries, count * 4)) {
            for (unsigned i = 0; i < count; ++i)
                note("manager import stub=%08x nid=%08x", (unsigned) (entries[i] - base), nids[i]);
        }
        cursor += size;
    }
    static const uint32_t exports[] = {0x03b30b7e, 0x100daeb9, 0x728e72a6, 0x861638ad};
    for (unsigned i = 0; i < sizeof(exports) / sizeof(exports[0]); ++i) {
        uintptr_t function = 0;
        int resolved = module_get_export_func(KERNEL_PID, "SceKernelModulemgr", TAI_ANY_LIBRARY,
                                              exports[i], &function);
        note("manager export nid=%08x result=%08x offset=%08x", exports[i], resolved,
             (unsigned) (function - base));
    }
}

static void inspect_release_entry(void)
{
    tai_module_info_t manager = {.size = sizeof(manager)};
    uintptr_t entry = 0;
    int queried = taiGetModuleInfoForKernel(KERNEL_PID, "SceKernelModulemgr", &manager);
    int resolved = module_get_export_func(KERNEL_PID, "SceKernelModulemgr", TAI_ANY_LIBRARY,
                                          0x0975b104, &entry);
    note("release entry query=%08x resolve=%08x nid=%08x address=%08x",
         queried, resolved, manager.module_nid, (unsigned) entry);
    int (*system_status)(void) = NULL;
    int (*development_mode)(void) = NULL;
    int status_query = module_get_export_func(KERNEL_PID, "SceSysmem", TAI_ANY_LIBRARY,
                                              0x5c426b19, (uintptr_t *) &system_status);
    int development_query = module_get_export_func(KERNEL_PID, "SceSblACMgr", TAI_ANY_LIBRARY,
                                                   0xbba13d9c, (uintptr_t *) &development_mode);
    note("release environment status=%08x development=%08x; read only",
         status_query < 0 ? status_query : system_status(),
         development_query < 0 ? development_query : development_mode());
    uintptr_t code = entry & ~(uintptr_t) 1;
    if (queried < 0 || resolved < 0 || !contains(manager.modid, code, 0x800))
        return;
    SceUID file = ksceIoOpen("ux0:data/Celeste/venezia-probe/library-release-code.bin",
                             SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (file < 0)
        return;
    note("release entry dump=%d; read only", ksceIoWrite(file, (const void *) code, 0x800));
    ksceIoClose(file);
    uintptr_t base = 0, end = 0;
    if (module_get_offset(KERNEL_PID, manager.modid, 0, 0, &base) < 0)
        return;
    describe_manager_symbols(&manager, base);
    // Keep private disassembly evidence bounded to this module's text segment.
    unsigned low = 0, high = 0x40000;
    while (low + 1 < high) {
        unsigned middle = low + (high - low) / 2;
        if (!module_get_offset(KERNEL_PID, manager.modid, 0, middle, &end))
            low = middle;
        else
            high = middle;
    }
    file = ksceIoOpen("ux0:data/Celeste/venezia-probe/modulemgr-text.bin",
                      SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (file >= 0) {
        note("module manager text=%08x bytes=%u dump=%d; read only", (unsigned) base,
             low, ksceIoWrite(file, (const void *) base, low));
        ksceIoClose(file);
    }
}

static void inspect(void)
{
    tai_module_info_t module = {.size = sizeof(module)};
    int result = taiGetModuleInfoForKernel(KERNEL_PID, "VnzSession", &module);
    note("provider query=%08x id=%08x nid=%08x exports=%08x..%08x",
         result, module.modid, module.module_nid,
         (unsigned) module.exports_start, (unsigned) module.exports_end);
    if (result < 0)
        return;

    for (uintptr_t cursor = module.exports_start; cursor < module.exports_end;) {
        if (module.exports_end - cursor < 0x20 || !contains(module.modid, cursor, 0x20)) {
            note("export range outside provider segments at=%08x", (unsigned) cursor);
            break;
        }
        const uint16_t *header = (const void *) cursor;
        const uint32_t *words = (const void *) cursor;
        note("export at=%08x size=%04x version=%04x flags=%04x functions=%u "
             "nid=%08x name=%08x nids=%08x entries=%08x",
             (unsigned) cursor, header[0], header[1], header[2], header[3],
             words[4], words[5], words[6], words[7]);
        if (header[0] < 0x20 || header[0] > module.exports_end - cursor)
            break;
        cursor += header[0];
    }

    int (*list_libraries)(SceUID, SceUID, SceUID *, SceSize *) = NULL;
    int (*library_info)(SceUID, SceUID, SceKernelModuleLibraryInfo *) = NULL;
    int resolved = module_get_export_func(KERNEL_PID, "SceKernelModulemgr", TAI_ANY_LIBRARY,
                                          0x7e3f9f55, (uintptr_t *) &list_libraries);
    resolved |= module_get_export_func(KERNEL_PID, "SceKernelModulemgr", TAI_ANY_LIBRARY,
                                       0xb54482af, (uintptr_t *) &library_info);
    if (resolved < 0) {
        note("library query functions=%08x", resolved);
        return;
    }
    SceUID libraries[8];
    SceSize count = 8;
    result = list_libraries(KERNEL_PID, module.modid, libraries, &count);
    note("export list=%08x count=%u", result, count);
    if (result < 0 || count > 8)
        return;
    for (unsigned i = 0; i < count; ++i) {
        SceKernelModuleLibraryInfo library = {.size = sizeof(library)};
        result = library_info(KERNEL_PID, libraries[i], &library);
        note("library=%08x query=%08x nid=%08x flags=%04x imported=%u",
             libraries[i], result, library.libnid, library.flags, library.number_of_imported);
    }
}

int module_start(SceSize size, const void *arguments)
{
    unsigned stage = 0;
    if (size == sizeof(stage) && arguments)
        memcpy(&stage, arguments, sizeof(stage));
    log_fd = ksceIoOpen("ux0:data/Celeste/venezia-probe/provider-inspect.log",
                        SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (log_fd < 0)
        return SCE_KERNEL_START_FAILED;
    note("INSPECT BEGIN stage=%u", stage);
    if (stage == 1)
        inspect_release_entry();
    inspect();
    note("INSPECT END stage=%u; metadata only", stage);
    ksceIoClose(log_fd);
    log_fd = -1;
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    return SCE_KERNEL_STOP_SUCCESS;
}
