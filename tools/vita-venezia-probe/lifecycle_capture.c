/* Read the displayed planes without changing power state or framebuffer ownership. */
#include <psp2kern/display.h>
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/sysmem.h>
#include <stdint.h>

void vnz_capture_display(SceUID log)
{
    int head = ksceDisplayGetPrimaryHead();
    for (int plane = 0; plane < 2; ++plane) {
        SceDisplayFrameBufInfo info = {.size = sizeof(info)};
        int result = ksceDisplayGetProcFrameBufInternal(-1, head, plane, &info);
        char line[192];
        int length = snprintf(line, sizeof(line),
                              "display head=%d plane=%d query=%08x pid=%08x base=%08x "
                              "size=%ux%u pitch=%u format=%u\n",
                              head, plane, result, info.pid, (unsigned) info.framebuf.base,
                              info.framebuf.width, info.framebuf.height,
                              info.framebuf.pitch, info.framebuf.pixelformat);
        if (log >= 0 && length > 0 && (unsigned) length < sizeof(line))
            ksceIoWrite(log, line, length);
        SceDisplayFrameBuf *frame = &info.framebuf;
        if (result < 0 || !frame->base || !frame->width || !frame->height ||
            frame->width > 960 || frame->height > 544 ||
            frame->pitch < frame->width || frame->pitch > 2048 ||
            frame->pixelformat != SCE_DISPLAY_PIXELFORMAT_A8B8G8R8)
            continue;

        char path[96];
        snprintf(path, sizeof(path),
                 "ux0:data/Celeste/venezia-probe/lifecycle-plane%d.rgba", plane);
        SceUID file = ksceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
        if (file < 0)
            continue;
        uint32_t header[4] = {frame->width, frame->height, frame->pixelformat, frame->width};
        unsigned char row[960 * 4];
        unsigned bytes = frame->width * 4;
        unsigned rows = 0;
        result = ksceIoWrite(file, header, sizeof(header));
        if (result == sizeof(header)) {
            for (; rows < frame->height; ++rows) {
                uintptr_t source = (uintptr_t) frame->base + rows * frame->pitch * 4;
                // The process-aware copy rejects invalid or released user pages.
                result = ksceKernelCopyFromUserProc(info.pid, row, (const void *) source, bytes);
                if (result < 0)
                    break;
                result = ksceIoWrite(file, row, bytes);
                if (result != (int) bytes)
                    break;
            }
        }
        int closed = ksceIoClose(file);
        length = snprintf(line, sizeof(line), "display capture plane=%d rows=%u result=%08x close=%08x\n",
                          plane, rows, result, closed);
        if (log >= 0 && length > 0 && (unsigned) length < sizeof(line))
            ksceIoWrite(log, line, length);
    }
}
