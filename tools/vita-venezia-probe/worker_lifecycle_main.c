/* Keep decoder state across an observed LiveArea or full system sleep cycle.
 * Full sleep mode needs a person to wake the console; there is no wake alarm. */
#include "client.h"
#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <string.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

static FILE *log_file;
static vv_vita_client client;
static unsigned mode, use_worker, power_flags, power_count;
static unsigned power_events[32];
static unsigned char job[VV_JOB_INPUT_LIMIT];
static int16_t pcm[VV_JOB_OUTPUT_LIMIT / 2];

static void retain(const char *phase, int result)
{
    fprintf(log_file, "LIFECYCLE RECOVERY REQUIRED phase=%s result=%08x\n", phase, result);
    for (;;) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelDelayThread(1000000);
    }
}

static int power_callback(int id, int count, int flags, void *context)
{
    (void) id;
    (void) count;
    (void) context;
    power_flags |= (unsigned) flags;
    if (power_count < sizeof(power_events) / sizeof(power_events[0]))
        power_events[power_count++] = flags;
    return 0;
}

static int wait_once(void *context)
{
    (void) context;
    int result = sceKernelDelayThread(1000);
    return (unsigned) result == 0x8002802d ? 0 : result;
}

static void present_frame(void)
{
    // Open the worker first so display memory cannot occupy its fixed arena.
    SceUID block = sceKernelAllocMemBlock("VvLifecycleDisplay",
        SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 0x200000, NULL);
    unsigned *pixels = NULL;
    if (block < 0 || sceKernelGetMemBlockBase(block, (void **) &pixels))
        retain("display allocation", block);
    for (unsigned i = 0; i < 960 * 544; ++i)
        pixels[i] = i < 960 * 32 ? 0xff38beed : 0xff2d241a;
    SceDisplayFrameBuf frame = {
        .size = sizeof(frame), .base = pixels, .pitch = 960,
        .pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, .width = 960, .height = 544
    };
    int result = sceDisplaySetFrameBuf(&frame, SCE_DISPLAY_SETBUF_NEXTFRAME);
    if (result || sceDisplayWaitVblankStart())
        retain("display present", result);
    // The displayed allocation stays valid until process exit.
}

static void transition(void)
{
    if (!mode)
        return;
    for (unsigned i = 0; i < 20; ++i) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelDelayThreadCB(100000);
    }
    sceKernelCheckCallback();
    power_flags = power_count = 0;
    fprintf(log_file, "LIFECYCLE REQUEST mode=%u worker=%u pid=%08x time_us=%llu\n",
        mode, use_worker, sceKernelGetProcessId(),
        (unsigned long long) sceKernelGetSystemTimeWide());
    // Vita's Standby request powers off; Suspend preserves the running process.
    int result = mode == 1 ? sceAppMgrLaunchAppByUri(0, "psgm:open?titleid=VNZP00001") :
                            scePowerRequestSuspend();
    if (result)
        retain("transition request", result);

    // A returned request alone is not evidence of suspension. The runner also
    // requires independently recorded kernel events and the same owner PID.
    for (unsigned i = 0; i < 18000; ++i) {
        if (mode == 1 && i % 100 == 0)
            sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelDelayThreadCB(10000);
        if (mode == 2 && (power_flags & SCE_POWER_CB_SYSTEM_RESUME))
            break;
        if (mode == 1 && i >= 1000)
            break;
    }
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    fprintf(log_file, "LIFECYCLE RETURN mode=%u worker=%u pid=%08x power_flags=%08x time_us=%llu\n",
        mode, use_worker, sceKernelGetProcessId(), power_flags,
        (unsigned long long) sceKernelGetSystemTimeWide());
    for (unsigned i = 0; i < power_count; ++i)
        fprintf(log_file, "power event=%08x\n", power_events[i]);
    if (mode == 2 && !(power_flags & SCE_POWER_CB_SYSTEM_RESUME))
        retain("system resume not observed", power_flags);
}

static void replay(void)
{
    FILE *source = fopen(ROOT "jobs.vjr", "rb");
    FILE *output = fopen(ROOT "lifecycle-decoded.pcm", "wb");
    uint32_t header[4], total = 0, hash = 2166136261u;
    if (!source || !output || fread(header, sizeof(header), 1, source) != 1 ||
        header[0] != 0x31524a56 || header[1] < 4 || header[1] > 16384)
        retain("recording header", -1);
    for (unsigned index = 0; index < header[1]; ++index) {
        if (index == header[1] / 2)
            transition();
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        uint32_t expected[8];
        vv_job_reply reply = {0};
        if (fread(expected, sizeof(expected), 1, source) != 1 ||
            expected[0] < 16 || expected[0] > sizeof(job) || expected[1] > sizeof(pcm) ||
            total > header[2] || expected[1] > header[2] - total ||
            fread(job, expected[0], 1, source) != 1)
            retain("recording job", index);
        int result = vv_vita_client_job(&client, job, expected[0], pcm, sizeof(pcm), &reply);
        if (result || memcmp(&reply, expected + 2, sizeof(reply)))
            retain("Vorbis reply", result ? result : (int) index);
        if (expected[1] && fwrite(pcm, expected[1], 1, output) != 1)
            retain("PCM capture", index);
        for (unsigned byte = 0; byte < expected[1]; ++byte)
            hash = (hash ^ ((unsigned char *) pcm)[byte]) * 16777619u;
        total += expected[1];
    }
    if (fgetc(source) != EOF || ferror(source) || total != header[2] || hash != header[3] ||
        fclose(source) || fclose(output))
        retain("PCM verification", -1);
    fprintf(log_file, "LIFECYCLE PCM PASSED jobs=%u bytes=%u pcm_fnv=%08x\n",
        header[1], total, hash);
}

int main(void)
{
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    log_file = fopen(ROOT "worker-lifecycle.log", "w");
    if (!log_file)
        return 1;
    setvbuf(log_file, NULL, _IONBF, 0);
    FILE *config = fopen(ROOT "worker-lifecycle-config.txt", "r");
    if (!config)
        retain("configuration", -1);
    int parsed = fscanf(config, "%u %u", &use_worker, &mode);
    fclose(config);
    if (parsed != 2 || use_worker > 1 || mode > 2)
        retain("configuration values", -1);
    fprintf(log_file, "LIFECYCLE START mode=%u worker=%u pid=%08x\n",
        mode, use_worker, sceKernelGetProcessId());

    SceUID shim = -1;
    int status = 0;
    if (use_worker) {
        SceUID provider = taiLoadStartKernelModule(ROOT "worker-provider.skprx", 0, NULL, 0);
        if (provider < 0)
            retain("provider", provider);
        vv_vita_worker_call call = NULL;
        void *target = &call;
        shim = sceKernelLoadStartModule(ROOT "worker-client.suprx",
            sizeof(target), &target, 0, NULL, &status);
        if (shim < 0 || status || !call)
            retain("shim", shim < 0 ? shim : status);
        int result = vv_vita_client_open(&client, call, wait_once, NULL,
            sceKernelGetSystemTimeWide() + 1);
        if (result)
            retain("worker open", result);
    }
    present_frame();
    SceUID observer = taiLoadStartKernelModule(ROOT "lifecycle.skprx", 0, NULL, 0);
    if (observer < 0)
        retain("observer", observer);
    SceUID callback = sceKernelCreateCallback("VvPowerProbe", 0, power_callback, NULL);
    if (callback < 0 || scePowerRegisterCallback(callback))
        retain("power callback", callback);
    if (use_worker)
        replay();
    else
        transition();
    if (use_worker) {
        int result = vv_vita_client_close(&client);
        if (result)
            retain("worker close", result);
        result = sceKernelStopUnloadModule(shim, 0, NULL, 0, NULL, &status);
        if (result || status)
            retain("shim unload", result ? result : status);
    }
    if (scePowerUnregisterCallback(callback) || sceKernelDeleteCallback(callback))
        retain("callback cleanup", -1);
    int result = taiStopUnloadKernelModule(observer, 0, NULL, 0, NULL, &status);
    if (result || status)
        retain("observer cleanup", result ? result : status);
    fprintf(log_file, "LIFECYCLE PASSED mode=%u worker=%u pid=%08x jobs=%u quiescent=1\n",
        mode, use_worker, sceKernelGetProcessId(), client.jobs);
    fclose(log_file);
    return 0;
}
