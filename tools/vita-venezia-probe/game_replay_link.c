/* Optional link wrappers keep the reservation-only probe unchanged. */
#include "game_replay.h"
#include <vitasdk.h>
#include <stdio.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"

extern int __real_vnz_probe_mailbox_start(FILE *log);
extern int __real_vnz_probe_mailbox_stop(void);

static FILE *probe_log;
static int replay_started;

int __wrap_vnz_probe_mailbox_start(FILE *log)
{
    unsigned enabled = 0;
    FILE *config = fopen(ROOT "game-replay-enable.txt", "r");
    int parsed = config ? fscanf(config, "%u", &enabled) : 0;
    if (config)
        fclose(config);
    if (parsed != 1 || enabled > 1) {
        fprintf(log, "GAME RESERVE FAILED replay_configuration\n");
        return -1;
    }
    int result = __real_vnz_probe_mailbox_start(log);
    if (result)
        return result;
    probe_log = log;
    fprintf(log, "GAME REPLAY ENABLED enabled=%u\n", enabled);
    if (enabled) {
        result = vv_probe_game_replay_start();
        if (result) {
            fprintf(log, "GAME RESERVE FAILED replay_start=%08x\n", result);
            __real_vnz_probe_mailbox_stop();
            return result;
        }
        replay_started = 1;
    }
    return 0;
}

int __wrap_vnz_probe_mailbox_stop(void)
{
    if (replay_started) {
        int result = vv_probe_game_replay_stop();
        if (result) {
            // Do not close the decoder underneath a thread that failed to join.
            fprintf(probe_log, "GAME REPLAY RECOVERY REQUIRED join=%08x\n", result);
            for (;;) {
                sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
                sceKernelDelayThread(1000000);
            }
        }
        replay_started = 0;
        fprintf(probe_log, "GAME REPLAY JOINED\n");
    }
    return __real_vnz_probe_mailbox_stop();
}
