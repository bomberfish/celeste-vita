/* Compare native JPEG output while Vorbis jobs use the same media processor.
 * All fixtures and captures belong to the independent probe application. */
#include "client.h"
#include "media_observer.h"
#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
#define BLOCK_ALIGNMENT 0x40000u

/* VitaSDK currently puts mode before output. Both libvita2d_sys and Vita3K
 * describe this native export as input, size, output, size, mode, coefficients.
 * A separate symbol declaration keeps that correction local to this probe. */
extern int native_jpeg_decode(const unsigned char *input, SceSize input_bytes,
    unsigned char *output, SceSize output_bytes, int mode,
    void *coefficients, SceSize coefficient_bytes)
    __asm__("sceJpegDecodeMJpegYCbCr");

int _newlib_heap_size_user = 2 * 1024 * 1024;

static FILE *log_file;
static vv_vita_client client;
static SceUID shim = -1, reserved = -1, input_block = -1, output_block = -1;
static unsigned char *jpeg, *decoded, *golden;
static unsigned jpeg_bytes, allocation_bytes, coefficient_offset, jpeg_count;
static SceJpegOutputInfo info;
static unsigned char job[VV_JOB_INPUT_LIMIT];
static int16_t pcm[VV_JOB_OUTPUT_LIMIT / 2];
static unsigned concurrent, stop_jpeg;

static void retain(const char *phase, int result)
{
    media_observer_phase(0, 99, (unsigned) result);
    fprintf(log_file, "MEDIA RECOVERY REQUIRED phase=%s result=%08x\n", phase, result);
    for (;;) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelDelayThread(1000000);
    }
}

static int wait_once(void *context)
{
    (void) context;
    int result = sceKernelDelayThread(1000);
    return (unsigned) result == 0x8002802d ? 0 : result;
}

static void open_worker(void)
{
    SceUID provider = taiLoadStartKernelModule(ROOT "worker-provider.skprx", 0, NULL, 0);
    if (provider < 0)
        retain("provider", provider);
    vv_vita_worker_call call = NULL;
    void *target = &call;
    int status = 0;
    shim = sceKernelLoadStartModule(ROOT "worker-client.suprx",
        sizeof(target), &target, 0, NULL, &status);
    if (shim < 0 || status || !call)
        retain("shim", shim < 0 ? shim : status);
    int result = vv_vita_client_open(&client, call, wait_once, NULL,
                                      sceKernelGetSystemTimeWide() + 1);
    if (result)
        retain("worker open", result);
    fprintf(log_file, "MEDIA WORKER READY generation=%llu\n",
            (unsigned long long) client.generation);
}

static void prepare_jpeg(void)
{
    FILE *source = fopen(ROOT "media-control.jpg", "rb");
    if (!source || fseek(source, 0, SEEK_END))
        retain("JPEG input", -1);
    long size = ftell(source);
    if (size <= 0 || size > (long) BLOCK_ALIGNMENT || fseek(source, 0, SEEK_SET))
        retain("JPEG size", -1);
    jpeg_bytes = size;
    input_block = sceKernelAllocMemBlock("VvJpegInput",
        SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, BLOCK_ALIGNMENT, NULL);
    if (input_block < 0 || sceKernelGetMemBlockBase(input_block, (void **) &jpeg) < 0)
        retain("JPEG allocation", input_block);
    if (fread(jpeg, jpeg_bytes, 1, source) != 1 || fclose(source))
        retain("JPEG read", -1);

    SceJpegMJpegInitParam parameters = {.size = sizeof(parameters)};
    int result = sceJpegInitMJpegWithParam(&parameters);
    fprintf(log_file, "JPEG init=%08x\n", result);
    if (result)
        retain("JPEG init", result);
    result = sceJpegGetOutputInfo(jpeg, jpeg_bytes, -1, 0, &info);
    fprintf(log_file, "JPEG info=%08x color=%08x width=%u height=%u output=%u temp=%u coef=%u pitch=%u/%u\n",
            result, info.colorSpace, info.width, info.height, info.outputSize,
            info.unk_0xc, info.unk_0x10, info.pitch[0].x, info.pitch[0].y);
    if (result || info.width != 320 || info.height != 240 ||
        !info.outputSize || info.outputSize > 1024 * 1024 || info.unk_0x10 > 1024 * 1024)
        retain("JPEG info", result);
    coefficient_offset = (info.outputSize + 255) & ~63u;
    allocation_bytes = (coefficient_offset + info.unk_0x10 + 256 +
                         BLOCK_ALIGNMENT - 1) & ~(BLOCK_ALIGNMENT - 1);
    output_block = sceKernelAllocMemBlock("VvJpegOutput",
        SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, allocation_bytes, NULL);
    if (output_block < 0 || sceKernelGetMemBlockBase(output_block, (void **) &decoded) < 0)
        retain("JPEG output", output_block);
    golden = malloc(info.outputSize);
    if (!golden)
        retain("JPEG reference", -1);
}

static void decode_jpeg(const char *phase)
{
    // Companion's no-sleep lock does not inhibit display-off suspension.
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    media_observer_phase(1, 1, jpeg_count);
    memset(decoded, 0xa5, allocation_bytes);
    media_observer_phase(1, 2, jpeg_count);
    SceUInt64 start = sceKernelGetSystemTimeWide();
    int result = native_jpeg_decode(jpeg, jpeg_bytes, decoded, info.outputSize, 0,
        info.unk_0x10 ? decoded + coefficient_offset : NULL, info.unk_0x10);
    SceUInt64 end = sceKernelGetSystemTimeWide();
    media_observer_phase(1, 3, jpeg_count);
    unsigned packed_pitch = (info.pitch[0].x << 16) | info.pitch[0].y;
    if (result < 0 || (unsigned) result != packed_pitch)
        retain("JPEG decode", result);
    for (unsigned i = info.outputSize; i < allocation_bytes; ++i) {
        if (i >= coefficient_offset && i < coefficient_offset + info.unk_0x10)
            continue;
        if (decoded[i] != 0xa5)
            retain("JPEG guard", i);
    }
    if (!jpeg_count) {
        memcpy(golden, decoded, info.outputSize);
        FILE *output = fopen(ROOT "media-decoded.yuv", "wb");
        if (!output || fwrite(decoded, info.outputSize, 1, output) != 1 || fclose(output))
            retain("JPEG capture", -1);
    } else if (memcmp(golden, decoded, info.outputSize)) {
        retain("JPEG mismatch", jpeg_count);
    }
    ++jpeg_count;
    media_observer_phase(1, 4, jpeg_count);
    fprintf(log_file, "JPEG passed phase=%s count=%u result=%08x start_us=%llu end_us=%llu\n",
            phase, jpeg_count, result, (unsigned long long) start, (unsigned long long) end);
    media_observer_phase(1, 5, jpeg_count);
}

static int jpeg_thread(SceSize size, void *arguments)
{
    (void) size;
    (void) arguments;
    while (!__atomic_load_n(&stop_jpeg, __ATOMIC_ACQUIRE)) {
        decode_jpeg("concurrent");
        sceKernelDelayThread(1000);
    }
    return 0;
}

static void replay(void)
{
    media_observer_phase(0, 1, 0);
    FILE *source = fopen(ROOT "jobs.vjr", "rb");
    media_observer_phase(0, 2, 0);
    FILE *output = fopen(ROOT "media-decoded.pcm", "wb");
    uint32_t header[4], total = 0, hash = 2166136261u;
    if (!source || !output || fread(header, sizeof(header), 1, source) != 1 ||
        header[0] != 0x31524a56 || !header[1] || header[1] > 16384)
        retain("recording header", -1);
    for (unsigned index = 0; index < header[1]; ++index) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        media_observer_phase(0, 3, index);
        uint32_t expected[8];
        vv_job_reply reply = {0};
        if (fread(expected, sizeof(expected), 1, source) != 1 ||
            expected[0] < 16 || expected[0] > sizeof(job) || expected[1] > sizeof(pcm) ||
            total > header[2] || expected[1] > header[2] - total ||
            fread(job, expected[0], 1, source) != 1)
            retain("recording job", index);
        media_observer_phase(0, 4, index);
        int result = vv_vita_client_job(&client, job, expected[0], pcm, sizeof(pcm), &reply);
        media_observer_phase(0, 5, index);
        if (result || memcmp(&reply, expected + 2, sizeof(reply)))
            retain("Vorbis reply", result ? result : (int) index);
        if (expected[1] && fwrite(pcm, expected[1], 1, output) != 1)
            retain("Vorbis capture", index);
        media_observer_phase(0, 6, index);
        for (unsigned byte = 0; byte < expected[1]; ++byte)
            hash = (hash ^ ((unsigned char *) pcm)[byte]) * 16777619u;
        total += expected[1];
        if (!concurrent)
            decode_jpeg("between-jobs");
    }
    media_observer_phase(0, 7, header[1]);
    if (fgetc(source) != EOF || ferror(source) || total != header[2] || hash != header[3] ||
        fclose(source) || fclose(output))
        retain("Vorbis PCM", -1);
    fprintf(log_file, "MEDIA VORBIS PASSED jobs=%u bytes=%u pcm_fnv=%08x\n",
            header[1], total, hash);
    media_observer_phase(0, 8, header[1]);
}

int main(void)
{
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    unsigned worker = 0;
    FILE *config = fopen(ROOT "media-config.txt", "r");
    if (!config)
        return 1;
    int parsed = fscanf(config, "%u", &worker);
    fclose(config);
    if (parsed != 1 || worker > 3)
        return 1;
    concurrent = worker == 2;
    int native_first = worker == 3;
    log_file = fopen(ROOT "media-user.log", "w");
    if (!log_file)
        return 1;
    setvbuf(log_file, NULL, _IONBF, 0);
    fprintf(log_file, "MEDIA START worker=%u\n", worker);
    SceIoDevInfo storage = {0};
    int storage_result = sceIoDevctl("ux0:", 0x3001, NULL, 0, &storage, sizeof(storage));
    fprintf(log_file, "MEDIA storage=%08x free_bytes=%llu battery_percent=%d\n",
            storage_result, (unsigned long long) storage.free_size, scePowerGetBatteryLifePercent());
    scePowerSetArmClockFrequency(444);
    if (worker && !native_first) {
        open_worker();
    } else {
        // Give the standalone JPEG control the same preceding 4 MiB allocation.
        reserved = sceKernelAllocMemBlock("VvMediaControl",
            SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 4 * 1024 * 1024, NULL);
        if (reserved < 0)
            retain("control allocation", reserved);
    }
    prepare_jpeg();
    decode_jpeg("initial");
    if (native_first) {
        // Keep JPEG initialized while the custom decoder opens. Release only
        // the reservation, leaving the JPEG buffers at their existing addresses.
        if (sceKernelFreeMemBlock(reserved))
            retain("release reservation", -1);
        reserved = -1;
        open_worker();
    }
    SceUID jpeg_worker = -1;
    if (concurrent) {
        jpeg_worker = sceKernelCreateThread("VvJpegConcurrent", jpeg_thread,
            0x10000100, 0x10000, 0, 0, NULL);
        if (jpeg_worker < 0 || sceKernelStartThread(jpeg_worker, 0, NULL))
            retain("JPEG thread", jpeg_worker);
        if (media_observer_start(jpeg_worker))
            retain("observer start", -1);
    }
    if (worker)
        replay();
    else
        for (unsigned i = 0; i < 29; ++i)
            decode_jpeg("standalone");
    if (concurrent) {
        __atomic_store_n(&stop_jpeg, 1, __ATOMIC_RELEASE);
        if (sceKernelWaitThreadEnd(jpeg_worker, NULL, NULL) || sceKernelDeleteThread(jpeg_worker))
            retain("JPEG join", -1);
        if (media_observer_stop())
            retain("observer stop", -1);
    }
    int result = 0;
    if (!native_first) {
        result = sceJpegFinishMJpeg();
        if (result)
            retain("JPEG finish", result);
    }
    if (worker) {
        result = vv_vita_client_close(&client);
        if (result)
            retain("worker close", result);
        int status = 0;
        result = sceKernelStopUnloadModule(shim, 0, NULL, 0, NULL, &status);
        if (result < 0 || status)
            retain("shim unload", result < 0 ? result : status);
    }
    if (native_first) {
        decode_jpeg("after-worker-close");
        result = sceJpegFinishMJpeg();
        if (result)
            retain("existing JPEG finish", result);
    }
    SceJpegMJpegInitParam parameters = {.size = sizeof(parameters)};
    result = sceJpegInitMJpegWithParam(&parameters);
    if (result)
        retain("JPEG reopen", result);
    decode_jpeg("after-close");
    result = sceJpegFinishMJpeg();
    if (result || sceKernelFreeMemBlock(output_block) || sceKernelFreeMemBlock(input_block) ||
        (reserved >= 0 && sceKernelFreeMemBlock(reserved)))
        retain("media cleanup", result);
    free(golden);
    fprintf(log_file, "MEDIA PASSED worker=%u JPEGs=%u jobs=%u quiescent=1\n",
            worker, jpeg_count, client.jobs);
    fclose(log_file);
    sceKernelExitProcess(0);
    return 0;
}
