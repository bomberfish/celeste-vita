/* Private read-only CPU observations; all calls belong to the mixer thread. */
#ifndef GAME_CPU_H
#define GAME_CPU_H

void game_cpu_sample(unsigned first_frame, unsigned rate);
void game_cpu_dump(void);

#endif
