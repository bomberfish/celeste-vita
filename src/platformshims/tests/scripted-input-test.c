/* Exercise real replay timing without a device or filesystem. Each scenario
 * runs in a fresh process, matching startup-only marker handling. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../scripted_input.c"

static uint64_t clock_us = 1000000;
static int relative, stop_at_level, physical, cursor;
static const char script[] = "3.0 a 0.2\n";

SceUID sceIoOpen(const char *path, int flags, int mode)
{
    (void) flags;
    (void) mode;
    if (!strcmp(path, SCRIPT_PATH)) return 1;
    if (strstr(path, "autoinput-from-level")) return relative ? 2 : -1;
    if (strstr(path, "autoinput-stop-at-level")) return stop_at_level ? 3 : -1;
    return -1;
}

int sceIoClose(SceUID fd) { (void) fd; return 0; }
int sceIoLseek(SceUID fd, int offset, int whence)
{
    assert(fd == 1);
    cursor = whence == SCE_SEEK_END ? (int) strlen(script) : offset;
    return cursor;
}
int sceIoRead(SceUID fd, void *data, SceSize count)
{
    assert(fd == 1 && cursor + count <= strlen(script));
    memcpy(data, script + cursor, count);
    cursor += count;
    return count;
}
uint64_t sceKernelGetProcessTimeWide(void) { return clock_us; }
void monovita_logf(const char *format, ...) { (void) format; }
Uint8 SDL_GameControllerGetButton(SDL_GameController *pad, SDL_GameControllerButton button)
{
    (void) pad;
    (void) button;
    return physical;
}
Sint16 SDL_GameControllerGetAxis(SDL_GameController *pad, SDL_GameControllerAxis axis)
{
    (void) pad;
    (void) axis;
    return 0;
}
SDL_GameControllerButton SDL_GameControllerGetButtonFromString(const char *name)
{
    return !strcmp(name, "a") ? 0 : -1;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    relative = strcmp(argv[1], "normal") != 0;
    stop_at_level = !strcmp(argv[1], "stop");
    if (!strcmp(argv[1], "early-level"))
        vita_autoinput_level_started();

    assert(vita_SDL_GameControllerGetButton(NULL, 0) == 0);
    clock_us += 3000000;
    assert(vita_SDL_GameControllerGetButton(NULL, 0) == (!relative || g_levelStarted));

    if (relative && !g_levelStarted)
    {
        // Loading duration must never consume or execute a gameplay replay.
        clock_us += 100000000;
        assert(vita_SDL_GameControllerGetButton(NULL, 0) == 0);
        vita_autoinput_level_started();
        clock_us += 3000000;
        assert(vita_SDL_GameControllerGetButton(NULL, 0) == !stop_at_level);
    }
    clock_us += 200001;
    assert(vita_SDL_GameControllerGetButton(NULL, 0) == 0);
    physical = 1;
    assert(vita_SDL_GameControllerGetButton(NULL, 0) == 1);
    printf("PASS: %s replay timing and physical controls\n", argv[1]);
    return 0;
}
