/* Exercise texture fetches, CDRAM framebuffers and GXM alongside the decoder.
 * This is a deterministic graphics workload, not a Celeste performance model. */
#include "worker_graphics.h"
#include <vitasdk.h>
#include <vita2d.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
#define FRAME_LIMIT 32768u
#define WIDTH 960u
#define HEIGHT 544u

typedef struct {
    uint64_t start_us, end_us;
    uint32_t phase, palette;
} graphics_frame;

static const unsigned colors[2][4] = {
    {0xff2040e0, 0xff40d020, 0xffe04040, 0xff30b0d0},
    {0xffc06020, 0xff40a0d0, 0xffa040c0, 0xffd0c060}
};
static const unsigned background = 0xff181010;
static SceUID thread = -1, ready = -1;
static unsigned current_phase, stop_requested;

void vv_probe_graphics_phase(unsigned phase)
{
    __atomic_store_n(&current_phase, phase, __ATOMIC_RELEASE);
}

static int render_thread(unsigned bytes, void *argument)
{
    (void) bytes;
    (void) argument;
    FILE *log = fopen(ROOT "graphics.log", "w");
    if (!log)
        return -1;
    setvbuf(log, NULL, _IONBF, 0);
    graphics_frame *frames = calloc(FRAME_LIMIT, sizeof(*frames));
    if (!frames || vita2d_init_advanced(1024 * 1024) != 1) {
        fprintf(log, "GRAPHICS RECOVERY REQUIRED phase=init\n");
        return -1;
    }
    vita2d_set_vblank_wait(1);
    vita2d_set_clear_color(background);
    vita2d_texture_set_alloc_memblock_type(SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW);
    vita2d_texture *textures[2];
    for (unsigned palette = 0; palette < 2; ++palette) {
        textures[palette] = vita2d_create_empty_texture(64, 64);
        if (!textures[palette]) {
            fprintf(log, "GRAPHICS RECOVERY REQUIRED phase=texture\n");
            return -1;
        }
        vita2d_texture_set_filters(textures[palette],
            SCE_GXM_TEXTURE_FILTER_POINT, SCE_GXM_TEXTURE_FILTER_POINT);
        unsigned *pixels = vita2d_texture_get_datap(textures[palette]);
        unsigned stride = vita2d_texture_get_stride(textures[palette]) / 4;
        for (unsigned y = 0; y < 64; ++y) {
            for (unsigned x = 0; x < 64; ++x)
                pixels[y * stride + x] = colors[palette][(y / 32) * 2 + x / 32];
        }
    }

    fprintf(log, "GRAPHICS START width=%u height=%u tiles=120\n", WIDTH, HEIGHT);
    unsigned count = 0, after_close = 0;
    unsigned phase_counts[3] = {0};
    for (;;) {
        if (count == FRAME_LIMIT) {
            fprintf(log, "GRAPHICS RECOVERY REQUIRED phase=frame_limit\n");
            return -1;
        }
        unsigned phase = __atomic_load_n(&current_phase, __ATOMIC_ACQUIRE);
        unsigned palette = count & 1;
        graphics_frame *frame = &frames[count];
        *frame = (graphics_frame) {sceKernelGetSystemTimeWide(), 0, phase, palette};
        vita2d_start_drawing();
        vita2d_clear_screen();
        for (unsigned y = 0; y < 8; ++y) {
            for (unsigned x = 0; x < 15; ++x)
                vita2d_draw_texture(textures[palette], x * 64, y * 64);
        }
        vita2d_end_drawing();
        vita2d_wait_rendering_done();
        vita2d_swap_buffers();
        frame->end_us = sceKernelGetSystemTimeWide();

        // After swap, this is the completed front buffer. Test all four
        // quadrants of every tile without a full CPU scan every frame.
        const unsigned *pixels = vita2d_get_current_fb();
        for (unsigned y = 0; y < 16; ++y) {
            for (unsigned x = 0; x < 30; ++x) {
                unsigned actual = pixels[(y * 32 + 16) * WIDTH + x * 32 + 16];
                unsigned expected = colors[palette][(y & 1) * 2 + (x & 1)];
                if (actual != expected) {
                    fprintf(log, "GRAPHICS RECOVERY REQUIRED phase=pixels frame=%u "
                        "x=%u y=%u actual=%08x expected=%08x\n",
                        count, x, y, actual, expected);
                    return -1;
                }
            }
        }
        if (pixels[528 * WIDTH + 480] != background || phase > 2) {
            fprintf(log, "GRAPHICS RECOVERY REQUIRED phase=background_or_phase\n");
            return -1;
        }
        ++phase_counts[phase];
        ++count;
        if (count == 1)
            sceKernelSignalSema(ready, 1);
        if (phase == 2)
            ++after_close;
        if (count % 30 == 0)
            sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        if (__atomic_load_n(&stop_requested, __ATOMIC_ACQUIRE) && after_close >= 10)
            break;
    }

    // The host checks every pixel in the last frame independently.
    FILE *capture = fopen(ROOT "graphics.rgba", "wb");
    if (!capture || fwrite(vita2d_get_current_fb(), WIDTH * HEIGHT * 4, 1, capture) != 1 ||
        fclose(capture)) {
        fprintf(log, "GRAPHICS RECOVERY REQUIRED phase=capture\n");
        return -1;
    }
    capture = fopen(ROOT "graphics-frames.bin", "wb");
    if (!capture || fwrite(frames, sizeof(*frames), count, capture) != count || fclose(capture)) {
        fprintf(log, "GRAPHICS RECOVERY REQUIRED phase=timings\n");
        return -1;
    }
    vita2d_free_texture(textures[1]);
    vita2d_free_texture(textures[0]);
    int result = vita2d_fini();
    fprintf(log, "GRAPHICS FINISHED frames=%u before=%u during=%u after=%u "
        "palette=%u fini=%d\n", count, phase_counts[0], phase_counts[1], phase_counts[2],
        frames[count - 1].palette, result);
    free(frames);
    fclose(log);
    return result == 1 ? 0 : -1;
}

int vv_probe_graphics_start(void)
{
    ready = sceKernelCreateSema("VvGraphicsReady", 0, 0, 1, NULL);
    if (ready < 0)
        return ready;
    thread = sceKernelCreateThread("VvGraphics", render_thread, 0x10000100,
        128 * 1024, 0, 0, NULL);
    if (thread < 0)
        return thread;
    int result = sceKernelStartThread(thread, 0, NULL);
    if (result)
        return result;
    SceUInt timeout = 10000000;
    return sceKernelWaitSema(ready, 1, &timeout);
}

int vv_probe_graphics_stop(void)
{
    __atomic_store_n(&stop_requested, 1, __ATOMIC_RELEASE);
    SceUInt timeout = 10000000;
    int status = 0;
    int result = sceKernelWaitThreadEnd(thread, &status, &timeout);
    if (result || status)
        return result ? result : status;
    result = sceKernelDeleteThread(thread);
    if (!result)
        result = sceKernelDeleteSema(ready);
    return result;
}
