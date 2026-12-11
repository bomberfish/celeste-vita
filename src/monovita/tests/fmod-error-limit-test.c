#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include "../vita_fmod_error_limit.h"

static unsigned reported;
static unsigned handle_reports;

static void *repeat_errors(void *unused)
{
    unsigned occurrence;
    (void) unused;
    for (int i = 0; i < 16384; i++) {
        if (vita_fmod_should_log_error(74, "EventInstance::setParameterValue",
                                      "layer3, 0", &occurrence)) {
            assert(occurrence != 0 && (occurrence & (occurrence - 1)) == 0);
            __atomic_add_fetch(&reported, 1, __ATOMIC_RELAXED);
        }
    }
    return NULL;
}

static void *repeat_handles(void *unused)
{
    unsigned occurrence;
    char parameters[32];
    (void) unused;
    for (int i = 0; i < 16384; i++) {
        /* Pointer text changes between calls; it must not defeat the limit. */
        snprintf(parameters, sizeof(parameters), "%08x", 0x81000000u + (unsigned) i);
        if (vita_fmod_should_log_error(30, "EventInstance::set3DAttributes",
                                      parameters, &occurrence)) {
            __atomic_add_fetch(&handle_reports, 1, __ATOMIC_RELAXED);
        }
    }
    return NULL;
}

int main(void)
{
    unsigned occurrence;
    pthread_t threads[4];
    vita_fmod_limit_errors(1);
    for (int i = 0; i < 4; i++) assert(!pthread_create(&threads[i], NULL, repeat_errors, NULL));
    for (int i = 0; i < 4; i++) assert(!pthread_join(threads[i], NULL));
    assert(reported == 17); /* 1 through 65536, powers of two. */
    assert(vita_fmod_should_log_error(74, "EventInstance::setParameterValue", "layer4, 1", &occurrence));
    assert(occurrence == 1);

    for (int i = 0; i < 100; i++) {
        assert(vita_fmod_should_log_error(38, "System::createSound", "bank", &occurrence));
        assert(vita_fmod_should_log_error(74, "EventInstance::setParameterValue", "progress, 0", &occurrence));
        assert(vita_fmod_should_log_error(74, "other", "layer3, 0", &occurrence));
        assert(vita_fmod_should_log_error(74, NULL, NULL, &occurrence));
        assert(vita_fmod_should_log_error(74, "EventInstance::setParameterValue", "layer", &occurrence));
        assert(vita_fmod_should_log_error(74, "EventInstance::setParameterValue", "layer30, 0", &occurrence));
    }
    vita_fmod_limit_errors(0);
    for (int i = 0; i < 100; i++) {
        assert(vita_fmod_should_log_error(74, "EventInstance::setParameterValue", "layer3, 0", &occurrence));
        assert(occurrence == 0);
    }

    vita_fmod_limit_repeated_errors(1);
    for (int i = 0; i < 4; i++) assert(!pthread_create(&threads[i], NULL, repeat_handles, NULL));
    for (int i = 0; i < 4; i++) assert(!pthread_join(threads[i], NULL));
    assert(handle_reports == 17);

    const char *ambience[] = {
        "raining, 0", "wind_direction, 1", "has_conveyors, 0", "strong_wind, 0",
    };
    for (unsigned parameter = 0; parameter < sizeof(ambience) / sizeof(ambience[0]); parameter++) {
        unsigned reports = 0;
        for (int i = 0; i < 4096; i++) {
            reports += vita_fmod_should_log_error(74, "EventInstance::setParameterValue",
                                                  ambience[parameter], &occurrence);
        }
        assert(reports == 13 && occurrence == 4096);
    }

    const char *functions[] = {
        "EventInstance::stop", "EventInstance::release", "Channel::getPosition",
        "ChannelControl::isPlaying", "ChannelControl::stop",
    };
    for (unsigned function = 0; function < sizeof(functions) / sizeof(functions[0]); function++) {
        unsigned reports = 0;
        for (int i = 0; i < 4096; i++)
            reports += vita_fmod_should_log_error(30, functions[function], "0", &occurrence);
        assert(reports == 13 && occurrence == 4096);
    }

    for (int i = 0; i < 100; i++) {
        assert(vita_fmod_should_log_error(38, "EventInstance::set3DAttributes", "0", &occurrence));
        assert(occurrence == 0);
        assert(vita_fmod_should_log_error(30, "System::createSound", "bank", &occurrence));
        assert(vita_fmod_should_log_error(74, "EventInstance::setParameterValue", "progress, 0", &occurrence));
        assert(vita_fmod_should_log_error(74, "EventInstance::setParameterValue", "raining_extra, 0", &occurrence));
        assert(vita_fmod_should_log_error(74, "EventInstance::setParameterValue", "raining", &occurrence));
        assert(vita_fmod_should_log_error(74, "EventInstance::setParameterValue", "has_conveyors_extra, 0", &occurrence));
        assert(vita_fmod_should_log_error(74, "EventInstance::setParameterValue", "strong_wind_extra, 0", &occurrence));
        assert(vita_fmod_should_log_error(74, "other", "raining, 0", &occurrence));
    }

    vita_fmod_limit_repeated_errors(0);
    for (int i = 0; i < 100; i++) {
        assert(vita_fmod_should_log_error(30, "EventInstance::set3DAttributes", "0", &occurrence));
        assert(occurrence == 0);
        for (unsigned parameter = 0; parameter < sizeof(ambience) / sizeof(ambience[0]); parameter++) {
            assert(vita_fmod_should_log_error(74, "EventInstance::setParameterValue", ambience[parameter], &occurrence));
            assert(occurrence == 0);
        }
    }
    puts("Concurrent layer/handle floods are bounded; ambience categories, unrelated failures and disabled modes passed.");
    return 0;
}
