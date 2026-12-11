/* Graphics-only control: verify the same GXM workload before loading Venezia. */
#include "worker_graphics.h"
#include <vitasdk.h>
#include <stdio.h>

int _newlib_heap_size_user = 8 * 1024 * 1024;

int main(void)
{
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    scePowerSetArmClockFrequency(444);
    int result = vv_probe_graphics_start();
    if (!result) {
        vv_probe_graphics_phase(1);
        for (unsigned i = 0; i < 5; ++i) {
            sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
            sceKernelDelayThread(1000000);
        }
        vv_probe_graphics_phase(2);
        result = vv_probe_graphics_stop();
    }
    FILE *log = fopen("ux0:data/Celeste/venezia-probe/graphics-control.log", "w");
    if (log) {
        fprintf(log, "GRAPHICS CONTROL result=%08x arm_clock=%d\n", result,
            scePowerGetArmClockFrequency());
        fclose(log);
    }
    return result;
}
