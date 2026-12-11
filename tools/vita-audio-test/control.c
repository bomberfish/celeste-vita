/* Test-only capture and cooperative exit requests; absent from playable builds. */
#include "fmod_studio.h"
#include <SDL_events.h>
#include <vitasdk.h>
#include <stdio.h>
#include <string.h>

extern void vnz_probe_game_audio_update(FMOD_STUDIO_SYSTEM *system);

void cv_audio_test_update(FMOD_STUDIO_SYSTEM *system, FILE *log)
{
    static SceUInt64 next_poll;
    static int quit_queued;
    SceUInt64 now = sceKernelGetProcessTimeWide();
    if (now < next_poll)
        return;
    next_poll = now + 1000000;
    vnz_probe_game_audio_update(system);
    if (quit_queued)
        return;
    FILE *request = fopen("ux0:data/Celeste/venezia-probe/game-banks-stop.txt", "r");
    if (!request)
        return;
    char action[16] = {0};
    size_t bytes = fread(action, 1, sizeof(action) - 1, request);
    fclose(request);
    if (bytes == 5 && !memcmp(action, "exit\n", 5)) {
        SDL_Event event = {.type = SDL_QUIT};
        int queued = SDL_PushEvent(&event);
        fprintf(log, "GAME CODEC QUIT queued=%d\n", queued);
        quit_queued = queued == 1;
    }
}
