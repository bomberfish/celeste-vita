#include <stdint.h>
typedef uint8_t Uint8;
typedef int16_t Sint16;
typedef struct SDL_GameController SDL_GameController;
typedef int SDL_GameControllerButton;
typedef int SDL_GameControllerAxis;
Uint8 SDL_GameControllerGetButton(SDL_GameController *, SDL_GameControllerButton);
Sint16 SDL_GameControllerGetAxis(SDL_GameController *, SDL_GameControllerAxis);
SDL_GameControllerButton SDL_GameControllerGetButtonFromString(const char *);
typedef struct { int type; } SDL_Event;
int SDL_PollEvent(SDL_Event *);
