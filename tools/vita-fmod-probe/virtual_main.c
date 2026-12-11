/* Independent native FMOD test. It reads private probe assets and captures
 * audio/logs. Only explicit mep-* cases load the experimental kernel bridge. */
#include <vitasdk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fmod.h"
#include "../venezia-vorbis/studio_virtual_probe.h"
#include "../vita-venezia-probe/mailbox_client.h"
#ifdef VV_VIRTUAL_GRAPHICS
#include "../vita-venezia-probe/worker_graphics.h"
#endif

#define ROOT "ux0:data/Celeste/venezia-probe/virtual/"
/* Includes the independent probe's 30-second recording, not game audio memory. */
int _newlib_heap_size_user = 24 * 1024 * 1024;

extern int vv_probe_mep_enable(FILE *log);
extern void vv_probe_mep_disable(void);
extern int vv_native_setups_prepare(SceUID module, const char *sources,
                                     const vv_fsb_index *index, FILE *log);
extern int vv_native_setup_lookup(uint32_t crc, const unsigned char **packet, size_t *bytes);

int main(void)
{
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    /* Vita's reserved stdout/stderr descriptors do not support freopen. */
    FILE *log = fopen(ROOT "probe.log", "w");
    FILE *errors = fopen(ROOT "errors.log", "w");
    if (!log || !errors)
        return 1;
    setvbuf(log, NULL, _IONBF, 0);
    setvbuf(errors, NULL, _IONBF, 0);
    vv_studio_virtual_probe_logs(log, errors);
    fprintf(log, "NATIVE VIRTUAL PROBE STARTED\n");

    int result = 1;
#ifdef VV_VIRTUAL_GRAPHICS
    int graphics_started = 0;
#endif
    FILE *index_file = NULL;
    vv_fsb_index *index = NULL;
    vv_fsb_layout layout = {0};
    char test_case[32] = {0};
    FILE *file = fopen(ROOT "case.txt", "r");
    if (!file || !fgets(test_case, sizeof(test_case), file)) {
        if (file)
            fclose(file);
        goto finished;
    }
    fclose(file);
    test_case[strcspn(test_case, "\r\n")] = 0;
    int use_mep = !strncmp(test_case, "mep-", 4);
    const char *selected = test_case + (use_mep ? 4 : 0);
    int bank_reads = !strncmp(selected, "bank-", 5);
    if (bank_reads)
        selected += 5;
    int bounded = !strncmp(selected, "bounded-", 8);
    if (bounded)
        selected += 8;
    bounded |= bank_reads;
    char *plan = NULL;
    char *banks = ROOT "original-banks";
    char *event = "event:/ui/main/rollover_up";
    if (!strcmp(selected, "original"))
        plan = "-";
    else if (!strcmp(selected, "aligned"))
        plan = ROOT "aligned";
    else if (!strcmp(selected, "high"))
        plan = ROOT "high";
    else if (!strcmp(selected, "stream")) {
        plan = ROOT "stream";
        event = "event:/ui/main/button_select";
    } else if (!strcmp(selected, "original-stream")) {
        plan = "-";
        banks = ROOT "stream-banks";
        event = "event:/ui/main/button_select";
    } else if (!strcmp(selected, "city-loop") || !strcmp(selected, "original-city-loop")) {
        if (strcmp(selected, "original-city-loop") && !bank_reads)
            goto finished;
        plan = bank_reads ? ROOT "no-layout-sidecars" : "-";
        banks = ROOT "stream-banks";
        event = "event:/music/lvl1/main";
        setenv("VV_BANK_NAME", "music.bank", 1);
        setenv("VV_UPDATES", "600", 1);
        setenv("VV_START_MS", "220000", 1);
    } else {
        fprintf(errors, "Unknown case: %s\n", test_case);
        goto finished;
    }
    fprintf(log, "case=%s\n", test_case);
    file = fopen(ROOT "playback.txt", "r");
    if (file) {
        unsigned updates = 0, start_ms = 0;
        int parsed = fscanf(file, "%u %u", &updates, &start_ms);
        fclose(file);
        if (parsed != 2 || !updates || updates > 3000 || start_ms > 3600000)
            goto finished;
        char value[16];
        snprintf(value, sizeof(value), "%u", updates);
        setenv("VV_UPDATES", value, 1);
        snprintf(value, sizeof(value), "%u", start_ms);
        setenv("VV_START_MS", value, 1);
    }
    file = fopen(ROOT "prime.txt", "r");
    if (file) {
        unsigned updates = 0;
        int parsed = fscanf(file, "%u", &updates);
        fclose(file);
        if (parsed != 1 || updates > 500)
            goto finished;
        char value[16];
        snprintf(value, sizeof(value), "%u", updates);
        setenv("VV_PRIME_UPDATES", value, 1);
    }
    file = fopen(ROOT "schedule.txt", "r");
    if (file) {
        unsigned milliseconds = 0;
        int parsed = fscanf(file, "%u", &milliseconds);
        fclose(file);
        if (parsed != 1 || milliseconds > 2000)
            goto finished;
        char value[16];
        snprintf(value, sizeof(value), "%u", milliseconds);
        setenv("VV_STREAM_DELAY_MS", value, 1);
    }
    file = fopen(ROOT "stream-buffer.txt", "r");
    if (file) {
        unsigned bytes = 0;
        int parsed = fscanf(file, "%u", &bytes);
        fclose(file);
        if (parsed != 1 || bytes > 1048576 || (bytes && (bytes < 4096 || bytes % 2048)))
            goto finished;
        char value[16];
        snprintf(value, sizeof(value), "%u", bytes);
        setenv("VV_STREAM_BUFFER_BYTES", value, 1);
    }
    file = fopen(ROOT "decode-buffer.txt", "r");
    if (file) {
        unsigned milliseconds = 0;
        int parsed = fscanf(file, "%u", &milliseconds);
        fclose(file);
        if (parsed != 1 || milliseconds > 2000 || (milliseconds && milliseconds < 50))
            goto finished;
        char value[16];
        snprintf(value, sizeof(value), "%u", milliseconds);
        setenv("VV_DECODE_BUFFER_MS", value, 1);
    }
    file = fopen(ROOT "fast-seek.txt", "r");
    if (file) {
        unsigned enabled = 0;
        int parsed = fscanf(file, "%u", &enabled);
        fclose(file);
        if (parsed != 1 || enabled > 1)
            goto finished;
        if (enabled)
            setenv("VV_FAST_SEEK", "1", 1);
    }
    file = fopen(ROOT "portable-view.txt", "r");
    if (file) {
        unsigned enabled = 0;
        int parsed = fscanf(file, "%u", &enabled);
        fclose(file);
        if (parsed != 1 || enabled > 1)
            goto finished;
        if (enabled)
            setenv("VV_PORTABLE_VIEW", "1", 1);
    }
    file = fopen(ROOT "trace-io.txt", "r");
    if (file) {
        unsigned enabled = 0;
        int parsed = fscanf(file, "%u", &enabled);
        fclose(file);
        if (parsed != 1 || enabled > 1)
            goto finished;
        if (enabled)
            setenv("VV_TRACE_IO", "1", 1);
    }
    setenv("VV_PACED", "1", 1);
    setenv("VV_LOG_READS", "1", 1);
    setenv("VV_CAPTURE_DSP", "1", 1);
    file = fopen(ROOT "realtime.txt", "r");
    if (file) {
        unsigned realtime = 0;
        int parsed = fscanf(file, "%u", &realtime);
        fclose(file);
        if (parsed != 1 || realtime > 1)
            goto finished;
        if (realtime) {
            setenv("VV_REALTIME", "1", 1);
            unsetenv("VV_LOG_READS");
        }
    }
    if (bounded)
        setenv("VV_BOUNDED", "1", 1);
    if (bank_reads)
        setenv("VV_BANK_READS", "1", 1);
    scePowerSetArmClockFrequency(444);
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    sceSysmoduleLoadModule(SCE_SYSMODULE_AUDIOCODEC);
    sceKernelLoadStartModule("vs0:sys/external/libfios2.suprx", 0, NULL, 0, NULL, NULL);
    sceKernelLoadStartModule("vs0:sys/external/libc.suprx", 0, NULL, 0, NULL, NULL);
    SceUID module = sceKernelLoadStartModule("ux0:data/Celeste/fmod/libfmodstudio.suprx",
                                             0, NULL, 0, NULL, NULL);
    fprintf(log, "module=%08x\n", module);
    if (module < 0)
        goto finished;

    file = fopen(ROOT "native-index.txt", "r");
    if (file) {
        unsigned enabled = 0;
        int parsed = fscanf(file, "%u", &enabled);
        fclose(file);
        if (parsed != 1 || enabled > 1 || (enabled && !bank_reads))
            goto finished;
        if (enabled) {
            char source[256];
            snprintf(source, sizeof(source), "%s/%s", banks,
                     !strcmp(selected, "city-loop") ? "music.bank" : "ui.bank");
            index = vv_probe_index_open_file(source, &index_file);
            if (!index)
                goto finished;
            vv_studio_virtual_probe_index(index);
            fprintf(log, "native index ready=%u; original bank metadata\n", vv_fsb_index_count(index));
        }
    }
    file = fopen(ROOT "native-layout.txt", "r");
    if (file) {
        unsigned enabled = 0;
        int parsed = fscanf(file, "%u", &enabled);
        fclose(file);
        if (parsed != 1 || enabled > 1 || (enabled && !index))
            goto finished;
        if (enabled) {
            vv_fsb_layout_options options = {
                2048, 131072, 0, !strcmp(selected, "stream") || !strcmp(selected, "city-loop")
            };
            if (vv_probe_layout_open_file(index_file, index, &options, &layout))
                goto finished;
            vv_studio_virtual_probe_layout(&layout);
            plan = ROOT "no-layout-sidecars";
            fprintf(log, "native layout ready=%u metadata=%u; generated from original bank\n",
                    layout.count, layout.prefix_bytes + layout.tail_bytes);
        }
    }
    file = fopen(ROOT "native-setups.txt", "r");
    if (file) {
        unsigned enabled = 0;
        int parsed = fscanf(file, "%u", &enabled);
        fclose(file);
        if (parsed != 1 || enabled > 1 || (enabled && !bank_reads))
            goto finished;
        if (enabled) {
            char sources[256];
            snprintf(sources, sizeof(sources), "%s/sources.bin", plan);
            if (vv_native_setups_prepare(module, sources, index, log))
                goto finished;
            vv_studio_virtual_probe_setups(vv_native_setup_lookup);
        }
    }

    void *pool = NULL;
    SceUID block = sceKernelAllocMemBlock("virtual_fmod", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
                                         48 * 1024 * 1024, NULL);
    if (block < 0 || sceKernelGetMemBlockBase(block, &pool) < 0)
        goto finished;
    if (FMOD_Memory_Initialize(pool, 48 * 1024 * 1024, NULL, NULL, NULL, 0xffffffff))
        goto finished;
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    if (use_mep) {
        if (bounded) {
            if (vnz_probe_mailbox_start(log))
                goto finished;
            vv_studio_virtual_probe_jobs(vnz_probe_mailbox_job);
        } else if (vv_probe_mep_enable(log)) {
            goto finished;
        }
    }
    char *args[] = {"virtual-probe", "native-fmod", banks, plan,
                    bank_reads ? ROOT "setups" : ROOT "fixtures", ROOT "output.wav", event};
#ifdef VV_VIRTUAL_GRAPHICS
    /* Reserve decoder CDRAM before GXM, then keep rendering through close. */
    fprintf(log, "native graphics enabled=1\n");
    if (vv_probe_graphics_start())
        goto finished;
    graphics_started = 1;
    vv_probe_graphics_phase(1);
#endif
    result = vv_studio_virtual_probe(7, args);
    if (use_mep) {
        if (bounded) {
            /* FMOD release has joined callbacks before the worker is stopped. */
            vv_studio_virtual_probe_jobs(NULL);
            if (vnz_probe_mailbox_stop())
                result = 1;
        } else {
            vv_probe_mep_disable();
        }
    }
    /* The module and its allocation stay valid until process teardown. */
finished:
#ifdef VV_VIRTUAL_GRAPHICS
    if (graphics_started) {
        vv_probe_graphics_phase(2);
        if (vv_probe_graphics_stop())
            result = 1;
    }
#endif
    vv_studio_virtual_probe_layout(NULL);
    vv_fsb_layout_clear(&layout);
    vv_studio_virtual_probe_index(NULL);
    vv_fsb_index_close(index);
    if (index_file)
        fclose(index_file);
    fprintf(log, "VIRTUAL PROBE FINISHED result=%d\n", result);
    fclose(errors);
    fclose(log);
    return result;
}
