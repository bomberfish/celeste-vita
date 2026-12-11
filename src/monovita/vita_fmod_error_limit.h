#ifndef VITA_FMOD_ERROR_LIMIT_H
#define VITA_FMOD_ERROR_LIMIT_H

void vita_fmod_limit_errors(int enabled);
void vita_fmod_limit_repeated_errors(int enabled);
int vita_fmod_should_log_error(int result, const char *function,
                              const char *parameters, unsigned *occurrence);

#endif
