#ifndef GAME_OUTPUT_AUDIT_H
#define GAME_OUTPUT_AUDIT_H

#include "fmod.h"

int game_output_audit_start(FMOD_SYSTEM *core, int mixer_rate);
/* Returns one when complete, zero while pending, or minus one on failure. */
int game_output_audit_ready(void);
int game_output_audit_detach(void);
int game_output_audit_finish(void);

#endif
