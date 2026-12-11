/* Whole-bank callback experiment, separate from the installed game's audio. */
#define _POSIX_C_SOURCE 200809L
#include "studio_virtual_probe.h"
#include "vnz_vorbis_setup.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef VV_NATIVE_FMOD
#include <vitasdk.h>
#include "setups.h"
#include "../vita-venezia-probe/mailbox_client.h"
#endif

#define ROOT "ux0:data/Celeste/venezia-probe/virtual/"

static const char *const names[] = {
    "Master Bank.bank", "Master Bank.strings.bank", "music.bank", "sfx.bank",
    "ui.bank", "dlc_music.bank", "dlc_sfx.bank"
};

typedef struct {
    uint32_t crc;
    const unsigned char *packet;
    size_t bytes;
} Setup;

#ifndef VV_NATIVE_FMOD
static Setup setups[64];
static unsigned setup_count;
static const char *setup_directory;
#endif
static vv_jobs jobs;
static atomic_flag job_gate = ATOMIC_FLAG_INIT;
#ifdef VV_NATIVE_FMOD
int _newlib_heap_size_user = 24 * 1024 * 1024;
/* Move this probe past the segment boundary to leave room for SCE metadata. */
__attribute__((used, section(".rodata")))
const unsigned char vv_bank_probe_velf_pad[16384] = {0};
static vv_vita_setups native_setups;
static int worker_started;
#endif

static int lookup_setup(void *context, uint32_t crc,
                        const unsigned char **packet, size_t *bytes)
{
    (void) context;
#ifdef VV_NATIVE_FMOD
    return vv_vita_setups_lookup(&native_setups, crc, packet, bytes);
#else
    for (unsigned i = 0; i < setup_count; ++i) {
        if (setups[i].crc == crc) {
            *packet = setups[i].packet;
            *bytes = setups[i].bytes;
            return VV_OK;
        }
    }
    if (setup_count == sizeof(setups) / sizeof(setups[0]))
        return VV_NOMEM;
    char path[4096];
    int length = snprintf(path, sizeof(path), "%s/%08x.bin", setup_directory, crc);
    if (length < 0 || (size_t) length >= sizeof(path))
        return VV_INVALID;
    FILE *file = fopen(path, "rb");
    if (!file)
        return VV_BAD_PACKET;
    struct stat info;
    if (fstat(fileno(file), &info) || info.st_size <= 0 || info.st_size > 65536) {
        fclose(file);
        return VV_BAD_PACKET;
    }
    unsigned char *data = malloc((size_t) info.st_size);
    if (!data) {
        fclose(file);
        return VV_NOMEM;
    }
    int result = fread(data, 1, (size_t) info.st_size, file) == (size_t) info.st_size;
    fclose(file);
    if (!result) {
        free(data);
        return VV_BAD_PACKET;
    }
    *packet = data;
    *bytes = (size_t) info.st_size;
    setups[setup_count++] = (Setup) {crc, *packet, *bytes};
    return VV_OK;
#endif
}

static int execute(void *context, const void *request, size_t bytes,
                     int16_t *pcm, size_t capacity, vv_job_reply *reply)
{
    (void) context;
#ifdef VV_NATIVE_FMOD
    if (worker_started)
        return vnz_probe_mailbox_job(request, bytes, pcm, capacity, reply);
#endif
    while (atomic_flag_test_and_set_explicit(&job_gate, memory_order_acquire))
        ;
    int result = vv_jobs_execute(&jobs, request, bytes, pcm, capacity, reply);
    atomic_flag_clear_explicit(&job_gate, memory_order_release);
    return result;
}

int main(int argc, char **argv)
{
    FILE *log = stdout, *errors = stderr;
    const char *library, *directory, *capture;
    unsigned enabled;
    const char *event;
#ifdef VV_NATIVE_FMOD
    (void) argc;
    (void) argv;
    log = fopen(ROOT "registry.log", "w");
    errors = fopen(ROOT "registry-errors.log", "w");
    if (!log || !errors)
        return 1;
    setvbuf(log, NULL, _IONBF, 0);
    setvbuf(errors, NULL, _IONBF, 0);
    unsigned test_case, updates, start;
    FILE *config = fopen(ROOT "registry.cfg", "r");
    int parsed = config ? fscanf(config, "%u %u %u %u", &enabled, &test_case, &updates, &start) : 0;
    if (config)
        fclose(config);
    if (parsed != 4 || enabled > 1 || test_case > 3 || !updates || updates > 3000 || start > 3600000)
        return 1;
    char value[32];
    snprintf(value, sizeof(value), "%u", updates);
    setenv("VV_UPDATES", value, 1);
    snprintf(value, sizeof(value), "%u", start);
    setenv("VV_START_MS", value, 1);
    if (test_case == 3)
        unsetenv("VV_REALTIME");
    else
        setenv("VV_REALTIME", "1", 1);
    if (test_case == 3) {
        /* Advance the mixer by frames, while keeping asynchronous stream reads.
         * Cold UI loading must not move its trigger relative to the music. */
        setenv("VV_PACED", "1", 1);
        setenv("VV_ASYNC_STREAMS", "1", 1);
        setenv("VV_AUDIBLE_PRIME", "1", 1);
    }
    setenv("VV_PRIME_UPDATES", "50", 1);
    setenv("VV_REFERENCE_MUSIC", ROOT "stream-banks/music.bank", 1);
    if (test_case >= 2)
        setenv("VV_SECOND_EVENT", "event:/ui/main/button_select", 1);
    event = test_case ? "event:/music/lvl1/main" : "event:/ui/main/button_select";
    directory = ROOT "original-banks";
    library = "native-fmod";
    capture = ROOT "registry.wav";
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    scePowerSetArmClockFrequency(444);
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    sceSysmoduleLoadModule(SCE_SYSMODULE_AUDIOCODEC);
    sceKernelLoadStartModule("vs0:sys/external/libfios2.suprx", 0, NULL, 0, NULL, NULL);
    sceKernelLoadStartModule("vs0:sys/external/libc.suprx", 0, NULL, 0, NULL, NULL);
    SceUID module = sceKernelLoadStartModule("ux0:data/Celeste/fmod/libfmodstudio.suprx",
                                             0, NULL, 0, NULL, NULL);
    if (module < 0 || vv_vita_setups_init(&native_setups, module))
        return 1;
    void *pool = NULL;
    SceUID allocation = sceKernelAllocMemBlock("registry_fmod", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
                                               48 * 1024 * 1024, NULL);
    if (allocation < 0 || sceKernelGetMemBlockBase(allocation, &pool) < 0 ||
        FMOD_Memory_Initialize(pool, 48 * 1024 * 1024, NULL, NULL, NULL, 0xffffffff))
        return 1;
#else
    if (argc != 8 || (strcmp(argv[1], "original") && strcmp(argv[1], "virtual"))) {
        fprintf(stderr, "usage: %s original|virtual library banks setups output.wav event second-event|-\n", argv[0]);
        return 2;
    }
    enabled = !strcmp(argv[1], "virtual");
    library = argv[2];
    directory = argv[3];
    setup_directory = argv[4];
    capture = argv[5];
    event = argv[6];
    if (strcmp(argv[7], "-"))
        setenv("VV_SECOND_EVENT", argv[7], 1);
    setenv("VV_PACED", "1", 1);
#endif
    setenv("VV_CAPTURE_DSP", "1", 1);
    setenv("VV_DECODE_BUFFER_MS", "100", 1);
    vv_studio_virtual_probe_logs(log, errors);
    const char *load_names[7];
    for (unsigned i = 0; i < 7; ++i)
        load_names[i] = names[i];
    if (!enabled && getenv("VV_REFERENCE_MUSIC"))
        load_names[2] = getenv("VV_REFERENCE_MUSIC");
    vv_studio_virtual_probe_banks(load_names, 7);
    fprintf(log, "BANK REGISTRY START enabled=%u\n", enabled);
    vv_jobs_init(&jobs);
    vv_probe_bank_files *files = NULL;
    if (enabled) {
        char paths[7][4096];
        vv_probe_bank_path inputs[7];
        for (unsigned i = 0; i < 7; ++i) {
            int length = snprintf(paths[i], sizeof(paths[i]), "%s/%s", directory, names[i]);
            if (length < 0 || (size_t) length >= sizeof(paths[i]))
                return 1;
            inputs[i] = (vv_probe_bank_path) {paths[i], i != 1, i == 2 || i == 5};
        }
        vv_fsb_layout_options options = {2048, 131072, 0, 0};
        files = vv_probe_bank_files_open(inputs, 7, &options, lookup_setup, NULL, execute, NULL);
        if (!files) {
            fprintf(log, "BANK REGISTRY FAILED preparation\n");
            return 1;
        }
#ifdef VV_NATIVE_FMOD
        fprintf(log, "BANK REGISTRY READY setups=%u\n", native_setups.packet_count);
#else
        fprintf(log, "BANK REGISTRY READY setups=%u\n", setup_count);
#endif
        vv_studio_virtual_probe_registry(files);
#ifdef VV_NATIVE_FMOD
        if (vnz_probe_mailbox_start(log))
            return 1;
        worker_started = 1;
#endif
    }
    char *arguments[] = {"bank-probe", (char *) library, (char *) directory, "-",
                         "unused", (char *) capture, (char *) event};
    int result = vv_studio_virtual_probe(7, arguments);
    if (result) {
        /* A failed FMOD release does not establish callback quiescence. Keep
         * their owners alive; native recovery observes process exit/reboots. */
        fprintf(log, "BANK REGISTRY FAILED playback=%d\n", result);
        return 1;
    }
    if (vv_probe_bank_files_close(files, log)) {
        fprintf(log, "BANK REGISTRY FAILED callbacks\n");
        return 1;
    }
    vv_studio_virtual_probe_registry(NULL);
#ifdef VV_NATIVE_FMOD
    if (worker_started && vnz_probe_mailbox_stop())
        return 1;
#else
    for (unsigned i = 0; i < setup_count; ++i)
        free((void *) setups[i].packet);
#endif
    vv_jobs_clear(&jobs);
    fprintf(log, "BANK REGISTRY FINISHED result=0\n");
    return 0;
}
