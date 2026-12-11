#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "session.h"
#ifdef VV_PROBE_LOCK_REENTRY
#include <stdatomic.h>

static atomic_int power_done;
static atomic_int power_enabled;
#ifdef VV_PROBE_LIVEAREA_URI
static atomic_int livearea_result;
#endif

static int refresh_idle_timers(SceSize size, void *argument)
{
    (void) size;
    (void) argument;
#ifdef VV_PROBE_LIVEAREA_URI
    SceInt64 started = sceKernelGetSystemTimeWide();
    int requested = 0;
#endif
    while (!atomic_load(&power_done)) {
        if (atomic_load(&power_enabled))
            sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
#ifdef VV_PROBE_LIVEAREA_URI
        if (!requested && sceKernelGetSystemTimeWide() - started >= 5000000) {
            requested = 1;
            atomic_store(&livearea_result,
                         sceAppMgrLaunchAppByUri(0, "psgm:open?titleid=VNZP00001"));
        }
#endif
        sceKernelDelayThread(1000000);
    }
    return 0;
}
#endif

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

int main(void)
{
#ifdef VV_PROBE_LOCK_CONTROL
    /* Start the control with fresh idle timers; explicit screen-off remains
     * available to its host runner while the kernel call is pending. */
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
#endif
    FILE *log = fopen(ROOT "probe.log", "w");
    if (!log)
        return 1;
#ifdef VV_PROBE_LIVEAREA_URI
    // Present an app frame so the URI requests a real foreground transition.
    SceUID display = sceKernelAllocMemBlock("VnzControlDisplay",
        SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 0x200000, NULL);
    unsigned *pixels = NULL;
    if (display < 0 || sceKernelGetMemBlockBase(display, (void **) &pixels) < 0) {
        fclose(log);
        return 1;
    }
    for (unsigned i = 0; i < 960 * 544; ++i)
        pixels[i] = i < 960 * 32 ? 0xff38beed : 0xff2d241a;
    SceDisplayFrameBuf frame = {
        .size = sizeof(frame), .base = pixels, .pitch = 960,
        .pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, .width = 960, .height = 544
    };
    int presented = sceDisplaySetFrameBuf(&frame, SCE_DISPLAY_SETBUF_NEXTFRAME);
    fprintf(log, "control display frame=%08x\n", presented);
    if (presented < 0) {
        sceKernelFreeMemBlock(display);
        fclose(log);
        return 1;
    }
    sceDisplayWaitVblankStart();
    // The displayed block remains owned by the app until process exit.
#endif
#ifdef VV_PROBE_LOCK_REENTRY
    /* The control's main thread stays in kernel space for 30 seconds. Keep
     * idle timeout out of the baseline; an explicit display-off still suspends. */
    unsigned tick_first = 1;
    FILE *power_config = fopen(ROOT "lock-control-power.txt", "r");
    if (power_config) {
        int parsed = fscanf(power_config, "%u", &tick_first);
        fclose(power_config);
        if (parsed != 1 || tick_first > 1) {
            fclose(log);
            return 1;
        }
    }
    atomic_store(&power_enabled, (int) tick_first);
#ifdef VV_PROBE_LIVEAREA_URI
    atomic_store(&livearea_result, -1);
#endif
    fprintf(log, "control periodic_tick_first=%u\n", tick_first);
    SceUID ticker = sceKernelCreateThread("VnzControlPower", refresh_idle_timers,
                                        0x10000100, 0x4000, 0, 0, NULL);
    if (ticker < 0 || sceKernelStartThread(ticker, 0, NULL) < 0) {
        if (ticker >= 0)
            sceKernelDeleteThread(ticker);
        fclose(log);
        return 1;
    }
#endif
    VnzProbeImage args = {0};
    args.size = 0x40000;
    args.repeats = 1;
#ifdef VV_DECODER_PROBE
    args.decoder = 1;
    args.size = 0x400000;
#endif
    unsigned fixture_offset = 0x200000, pcm_offset = 0x300000, capacity = 0x100000;
#ifdef VV_SERVICE_PROBE
    args.decoder = 2;
    fixture_offset = 0x210000;
    pcm_offset = 0x310000;
    capacity = 0xf0000;
#endif
    SceUID block = sceKernelAllocMemBlock("VnzCode", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                                         args.size, NULL);
    fprintf(log, "code block=%08x\n", block);
    fflush(log);
    fsync(fileno(log));
    if (block < 0 || sceKernelGetMemBlockBase(block, &args.image) < 0)
        goto finished;
    memset(args.image, 0, args.size);
    FILE *file = fopen(args.decoder ? ROOT "decoder.elf" : ROOT "smoke.elf", "rb");
    if (!file)
        goto finished;
    unsigned length = fread(args.image, 1, 0x40000, file);
    int extra = fgetc(file);
    fclose(file);
    if (length < 52 || extra != EOF || memcmp(args.image, "\177ELF", 4))
        goto finished;
    args.entry = ((unsigned *) args.image)[6] - 0x20000000;
    if (args.decoder) {
        file = fopen(ROOT "decoder-repeats.txt", "r");
        if (file) {
            int parsed = fscanf(file, "%u", &args.repeats);
            fclose(file);
            if (parsed != 1 || args.repeats < 1 || args.repeats > 8)
                goto finished;
        }
        file = fopen(ROOT "decoder.vvp", "rb");
        if (!file)
            goto finished;
        args.fixture_bytes = fread((char *) args.image + fixture_offset, 1, capacity, file);
        extra = fgetc(file);
        fclose(file);
        if (!args.fixture_bytes || extra != EOF)
            goto finished;
    }
    fprintf(log, "image bytes=%u entry=%08x\n", length, args.entry);
    fflush(log);
    fsync(fileno(log));
#ifdef VV_PROBE_SYSCALL
    SceUID module = taiLoadStartKernelModule(ROOT "smoke.skprx", 0, NULL, 0);
    fprintf(log, "module startup returned=%08x before session\n", module);
    fflush(log);
    fsync(fileno(log));
    if (module >= 0) {
        int bound = vnz_probe_session_bind();
        fprintf(log, "session shim loaded=%08x\n", bound);
        fflush(log);
        fsync(fileno(log));
        int session = bound;
#ifdef VV_PROBE_LOCK_REENTRY
        for (unsigned token = 1; bound == 0 && token <= 2; ++token) {
            args.repeats = token;
            if (token == 2)
                atomic_store(&power_enabled, 1);
            sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
            unsigned calls = 0;
            volatile unsigned *completed = (void *) ((char *) args.image + 0x3fff0);
            do {
                fprintf(log, "control user call token=%u call=%u\n", token, ++calls);
                fflush(log);
                fsync(fileno(log));
                session = vnz_probe_session_call(&args);
                fprintf(log, "control user return token=%u call=%u result=%08x\n",
                        token, calls, session);
                fprintf(log, "control user response token=%u completed=%u\n", token, *completed);
                if ((session == 0 || (unsigned) session == 0x8002802d) && *completed != token)
                    sceKernelDelayThread(1000);
            } while ((session == 0 || (unsigned) session == 0x8002802d) &&
                     *completed != token && calls < 8);
            if (*completed != token)
                session = -1;
            if (session != 0)
                break;
            fprintf(log, "control user complete token=%u calls=%u\n", token, calls);
#ifdef VV_PROBE_USER_WAIT
            // Keep the same caller and module lifetime while suspending in a
            // standard user syscall instead of inside the custom kernel call.
            fprintf(log, "control user waiting token=%u\n", token);
            fflush(log);
            fsync(fileno(log));
            SceInt64 deadline = sceKernelGetSystemTimeWide() + 30000000;
            while (sceKernelGetSystemTimeWide() < deadline) {
                int delayed = sceKernelDelayThread(100000);
                if (delayed < 0) {
                    session = delayed;
                    break;
                }
            }
            fprintf(log, "control user waited token=%u result=%08x\n", token, session);
            if (session < 0)
                break;
#endif
        }
#else
        session = bound < 0 ? bound : vnz_probe_session_call(&args);
#endif
        fprintf(log, "session syscall returned=%08x\n", session);
        int unbound = vnz_probe_session_unbind();
        fprintf(log, "session shim unloaded=%08x\n", unbound);
        if (unbound < 0) {
            fflush(log);
            fsync(fileno(log));
            for (;;)
                sceKernelDelayThread(1000000);
        }
    }
#else
    SceUID module = taiLoadStartKernelModule(ROOT "smoke.skprx", sizeof(args), &args, 0);
#endif
    fprintf(log, "smoke module=%08x\n", module);
    if (module >= 0) {
#ifdef VV_PROBE_SYSCALL
        /* The syscall export stays registered until reboot. The completed
         * session has already restored firmware and released every mapping. */
        fprintf(log, "MeP provider idle; retained until reboot\n");
#else
        int status = 0;
        int result = taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
        fprintf(log, "unload=%08x stop=%08x\n", result, status);
        if (result < 0 || status < 0) {
            fprintf(log, "RECOVERY REQUIRED: module unload failed; retaining allocation\n");
            fflush(log);
            fsync(fileno(log));
            for (;;)
                sceKernelDelayThread(1000000);
        }
#endif
        unsigned *decoded = (void *) ((char *) args.image + 256 + 12);
        if (args.decoder && decoded[0] == 0x56565031 &&
            decoded[4] >= 1 && decoded[4] <= 2 &&
            decoded[3] <= capacity / (decoded[4] * 2)) {
            unsigned bytes = decoded[3] * decoded[4] * 2;
            file = fopen(ROOT "decoded.pcm", "wb");
            if (file) {
                fprintf(log, "PCM saved=%u expected=%u\n",
                        fwrite((char *) args.image + pcm_offset, 1, bytes, file), bytes);
                fclose(file);
            }
        }
    }
finished:
#ifdef VV_PROBE_LOCK_REENTRY
    atomic_store(&power_done, 1);
    sceKernelWaitThreadEnd(ticker, NULL, NULL);
    sceKernelDeleteThread(ticker);
#ifdef VV_PROBE_LIVEAREA_URI
    fprintf(log, "control livearea URI result=%08x\n", atomic_load(&livearea_result));
#endif
#endif
    if (block >= 0)
        sceKernelFreeMemBlock(block);
    fprintf(log, "PROBE FINISHED\n");
    fclose(log);
    return 0;
}
