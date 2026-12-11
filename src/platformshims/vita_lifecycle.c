/* SDL's Vita backend does not forward AppMgr resume events to the game. */
#include <SDL.h>
#include <psp2/appmgr.h>

extern void monovita_logf(const char *format, ...);
extern void vita_settings_on_resume(void);

#ifdef CV_AUDIO_LIFECYCLE_TEST
extern void cv_audio_test_livearea_resume(void);
extern int cv_audio_test_livearea_open(void);
#endif

static void poll_lifecycle(void)
{
    static int disabled;
    if (disabled)
        return;

    SceAppMgrAppState state = {0};
    int result = _sceAppMgrGetAppState(&state, sizeof(state), 3);
    if (result < 0) {
        disabled = 1;
        monovita_logf("vita-lifecycle: AppMgr polling unavailable (%08x)", result);
        return;
    }

    /* Bound the drain so a malformed event count cannot block input polling. */
    unsigned count = state.systemEventNum;
    if (count > 16)
        count = 16;
    int resumed = 0;
    for (unsigned i = 0; i < count; i++) {
        SceAppMgrSystemEvent event = {0};
        if (sceAppMgrReceiveSystemEvent(&event) < 0)
            break;
        if (event.systemEvent == SCE_APPMGR_SYSTEMEVENT_ON_RESUME)
            resumed = 1;
    }
    if (resumed) {
        monovita_logf("vita-lifecycle: AppMgr resume received");
#ifdef CV_AUDIO_LIFECYCLE_TEST
        cv_audio_test_livearea_resume();
#endif
        vita_settings_on_resume();
    }
}

int vita_SDL_PollEvent(SDL_Event *event)
{
    static int begin_poll = 1;
    if (begin_poll) {
        begin_poll = 0;
        // FNA polls here on its game thread, before the next simulation update.
        poll_lifecycle();
    }
    int result = SDL_PollEvent(event);
    if (result == 0)
        begin_poll = 1;
    return result;
}

/* Used by the opt-in debug-session lifecycle test. */
int vita_lifecycle_open_livearea(void)
{
#ifdef CV_AUDIO_LIFECYCLE_TEST
    return cv_audio_test_livearea_open();
#else
    return sceAppMgrLaunchAppByUri(0, "psgm:play?titleid=CELE00001");
#endif
}
