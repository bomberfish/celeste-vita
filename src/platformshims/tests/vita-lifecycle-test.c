#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "../vita_lifecycle.c"

static unsigned queries, resumes, event_count, event_cursor;
static int state_result, receive_result, sdl_events;
static int events[32];

void monovita_logf(const char *format, ...) { (void) format; }
void vita_settings_on_resume(void) { resumes++; }

int _sceAppMgrGetAppState(SceAppMgrAppState *state, unsigned size, unsigned version)
{
    assert(size == sizeof(*state) && version == 3);
    queries++;
    state->systemEventNum = event_count - event_cursor;
    return state_result;
}

int sceAppMgrReceiveSystemEvent(SceAppMgrSystemEvent *event)
{
    if (receive_result < 0)
        return receive_result;
    assert(event_cursor < event_count);
    event->systemEvent = events[event_cursor++];
    return 0;
}

int SDL_PollEvent(SDL_Event *event)
{
    if (sdl_events == 0)
        return 0;
    event->type = sdl_events--;
    return 1;
}

int sceAppMgrLaunchAppByUri(int flags, const char *uri)
{
    assert(flags == 0 && strcmp(uri, "psgm:play?titleid=CELE00001") == 0);
    return 17;
}

int main(void)
{
    SDL_Event event;
    sdl_events = 2;
    event_count = 3;
    events[0] = 123;
    events[1] = events[2] = SCE_APPMGR_SYSTEMEVENT_ON_RESUME;
    assert(vita_SDL_PollEvent(&event) == 1 && event.type == 2);
    assert(resumes == 1 && queries == 1);
    assert(vita_SDL_PollEvent(&event) == 1 && event.type == 1);
    assert(vita_SDL_PollEvent(&event) == 0);
    assert(queries == 1);
    assert(vita_SDL_PollEvent(&event) == 0 && queries == 2 && resumes == 1);

    event_count = 32;
    event_cursor = 0;
    for (unsigned i = 0; i < event_count; i++)
        events[i] = SCE_APPMGR_SYSTEMEVENT_ON_RESUME;
    assert(vita_SDL_PollEvent(&event) == 0 && event_cursor == 16 && resumes == 2);
    assert(vita_SDL_PollEvent(&event) == 0 && event_cursor == 32 && resumes == 3);

    receive_result = -1;
    event_cursor = 0;
    assert(vita_SDL_PollEvent(&event) == 0 && event_cursor == 0 && resumes == 3);

    state_result = -1;
    assert(vita_SDL_PollEvent(&event) == 0);
    unsigned before = queries;
    sdl_events = 1;
    assert(vita_SDL_PollEvent(&event) == 1 && event.type == 1);
    assert(vita_SDL_PollEvent(&event) == 0 && queries == before);
    assert(vita_lifecycle_open_livearea() == 17);
    puts("PASS: resume events coalesce; SDL input survives bounded drains and API failures");
    return 0;
}
