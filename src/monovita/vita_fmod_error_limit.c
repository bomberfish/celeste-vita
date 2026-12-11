/* Keep repeated audio diagnostics without writing the same error every update.
 * This only filters reporting; FMOD receives every original command. */
#include <string.h>
#include "vita_fmod_error_limit.h"

static int limit_enabled;
static int repeated_enabled;
static unsigned layer_errors[10];
static unsigned ambience_errors[4];

static struct {
    const char *function;
    unsigned count;
} handle_errors[] = {
    { "EventInstance::set3DAttributes", 0 },
    { "EventInstance::stop", 0 },
    { "EventInstance::release", 0 },
    { "Channel::getPosition", 0 },
    { "ChannelControl::isPlaying", 0 },
    { "ChannelControl::stop", 0 },
};

void vita_fmod_limit_errors(int enabled)
{
    __atomic_store_n(&limit_enabled, enabled != 0, __ATOMIC_RELAXED);
}

void vita_fmod_limit_repeated_errors(int enabled)
{
    __atomic_store_n(&repeated_enabled, enabled != 0, __ATOMIC_RELAXED);
}

static int report_occurrence(unsigned *counter, unsigned *occurrence)
{
    unsigned count = __atomic_add_fetch(counter, 1, __ATOMIC_RELAXED);
    *occurrence = count;
    /* First, second, fourth, eighth... preserves evidence of continuing errors. */
    return count != 0 && (count & (count - 1)) == 0;
}

int vita_fmod_should_log_error(int result, const char *function,
                              const char *parameters, unsigned *occurrence)
{
    *occurrence = 0;
    if (function == NULL)
        return 1;

    if (result == 74 && parameters != NULL &&
        strcmp(function, "EventInstance::setParameterValue") == 0) {
        if (__atomic_load_n(&limit_enabled, __ATOMIC_RELAXED) &&
            strncmp(parameters, "layer", 5) == 0 &&
            parameters[5] >= '0' && parameters[5] <= '9' && parameters[6] == ',') {
            return report_occurrence(&layer_errors[parameters[5] - '0'], occurrence);
        }
        if (__atomic_load_n(&repeated_enabled, __ATOMIC_RELAXED)) {
            if (strncmp(parameters, "raining,", 8) == 0)
                return report_occurrence(&ambience_errors[0], occurrence);
            if (strncmp(parameters, "wind_direction,", 15) == 0)
                return report_occurrence(&ambience_errors[1], occurrence);
            if (strncmp(parameters, "has_conveyors,", 14) == 0)
                return report_occurrence(&ambience_errors[2], occurrence);
            if (strncmp(parameters, "strong_wind,", 12) == 0)
                return report_occurrence(&ambience_errors[3], occurrence);
        }
    }

    /* Ignore changing pointer text in these known INVALID_HANDLE diagnostics.
     * Other functions and error codes, including allocation failures, stay visible. */
    if (result == 30 && __atomic_load_n(&repeated_enabled, __ATOMIC_RELAXED)) {
        for (unsigned i = 0; i < sizeof(handle_errors) / sizeof(handle_errors[0]); i++) {
            if (strcmp(function, handle_errors[i].function) == 0)
                return report_occurrence(&handle_errors[i].count, occurrence);
        }
    }
    return 1;
}
