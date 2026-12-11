/* The private app's observer distinguishes real suspension from a stalled frame. */
#include <psp2/appmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <taihen.h>
#include <stdio.h>
#include <string.h>

extern void monovita_logf(const char *format, ...);

static SceUID observer = -1;
static SceUID owner = -1;
static unsigned power_flags;

static int power_callback(int id, int count, int flags, void *context)
{
    (void) id;
    (void) count;
    (void) context;
    power_flags |= (unsigned) flags;
    return 0;
}

static int system_sleep_requested(void)
{
    const char expected[] = "physical-wake-ready\n";
    char value[sizeof(expected)];
    FILE *file = fopen("ux0:data/Celeste/venezia-probe/game-system-sleep.txt", "rb");
    if (!file)
        return 0;
    size_t count = fread(value, 1, sizeof(value), file);
    int valid = count == sizeof(expected) - 1 &&
        !memcmp(value, expected, sizeof(expected) - 1) && !ferror(file);
    fclose(file);
    return valid ? 1 : -1;
}

void cv_audio_test_livearea_resume(void)
{
    if (observer < 0)
        return;
    int status = -1;
    int result = taiStopUnloadKernelModule(observer, 0, NULL, 0, NULL, &status);
    monovita_logf("GAME LIFE RESUME owner=%08x pid=%08x unload=%08x status=%08x",
                 owner, sceKernelGetProcessId(), result, status);
    if (result || status)
        monovita_logf("GAME LIFE FAILED observer cleanup");
    else
        observer = -1;
}

static int system_sleep(void)
{
    power_flags = 0;
    SceUID callback = sceKernelCreateCallback("CvAudioSleep", 0, power_callback, NULL);
    if (callback < 0) {
        monovita_logf("GAME LIFE FAILED power callback=%08x", callback);
        cv_audio_test_livearea_resume();
        return callback;
    }
    int result = scePowerRegisterCallback(callback);
    if (result) {
        monovita_logf("GAME LIFE FAILED power registration=%08x", result);
        sceKernelDeleteCallback(callback);
        cv_audio_test_livearea_resume();
        return result;
    }
    sceKernelCheckCallback();
    power_flags = 0;
    // Vita's Standby request powers off; Suspend preserves the running process.
    result = scePowerRequestSuspend();
    monovita_logf("GAME LIFE SYSTEM REQUEST pid=%08x result=%08x", owner, result);
    if (!result) {
        // Keep this thread in callback waits until a person wakes the console.
        // Worker/audio threads remain active until the system suspends them.
        for (unsigned i = 0; i < 60000; ++i) {
            sceKernelDelayThreadCB(10000);
            if (power_flags & SCE_POWER_CB_SYSTEM_RESUME)
                break;
        }
        // The intermediate RESUMING callback may be absent; the device also
        // exposes SUSPEND followed by the final RESUME notification.
        unsigned before_resume = SCE_POWER_CB_SYSTEM_SUSPEND | SCE_POWER_CB_SYSTEM_RESUMING;
        if (!(power_flags & before_resume) || !(power_flags & SCE_POWER_CB_SYSTEM_RESUME))
            result = -1;
    }
    int unregistered = scePowerUnregisterCallback(callback);
    int deleted = sceKernelDeleteCallback(callback);
    monovita_logf("GAME LIFE SYSTEM RETURN owner=%08x pid=%08x power_flags=%08x "
                 "unregister=%08x delete=%08x", owner, sceKernelGetProcessId(),
                 power_flags, unregistered, deleted);
    if (result || unregistered || deleted)
        monovita_logf("GAME LIFE FAILED system sleep result=%08x", result);
    cv_audio_test_livearea_resume();
    return result ? result : (unregistered ? unregistered : deleted);
}

int cv_audio_test_livearea_open(void)
{
    if (observer >= 0) {
        monovita_logf("GAME LIFE FAILED duplicate request");
        return -1;
    }
    int sleep = system_sleep_requested();
    if (sleep < 0) {
        monovita_logf("GAME LIFE FAILED invalid physical-wake marker");
        return -1;
    }
    owner = sceKernelGetProcessId();
    observer = taiLoadStartKernelModule(
        "ux0:data/Celeste/venezia-probe/lifecycle.skprx", 0, NULL, 0);
    if (observer < 0) {
        monovita_logf("GAME LIFE FAILED observer load=%08x", observer);
        return observer;
    }
    monovita_logf("GAME LIFE START pid=%08x observer=%08x", owner, observer);
    if (sleep)
        return system_sleep();
    int result = sceAppMgrLaunchAppByUri(0, "psgm:open?titleid=VNZG00001");
    monovita_logf("GAME LIFE REQUEST pid=%08x result=%08x", owner, result);
    if (result) {
        monovita_logf("GAME LIFE FAILED LiveArea request");
        cv_audio_test_livearea_resume();
    }
    return result;
}
