# Scripted input

Replayed by `src/platformshims/scripted_input.c` from
`ux0:data/Celeste/autoinput.txt`. Copy one of these over that path to use it;
delete the file and the port behaves as if the feature did not exist.

```
# <at seconds, from the game's first input poll> <button> <hold seconds>
18  a     0.15
21  dpright 6.0
```

Button names are SDL's (`a b x y back guide start dpup dpdown dpleft dpright
leftshoulder rightshoulder`), and "a" is the position, drawn as cross.

For debug checkpoint tests, use `AUTOPERF_DEBUG_SCENE` together with
`AUTOPERF_DEBUG_INPUT`. The harness installs `autoinput-from-level.txt`, which
holds scripted input until the first gameplay buffer and starts the replay clock
there. Leave five seconds for the entry wipe. `city-crossing-motion.txt` exercises
movement and hazards from `1|0|6|6`; use at least 40 profile windows so the full
64-second movement section runs. Its FPS includes movement/deaths and must be
reported separately from stationary comparisons. The harness restores the replay
and timing marker afterward.

`reflection-boss-motion.txt` uses `6|0|boss-00|boss-02`, where the boss alternates
beams and shots after the player moves. Use 40 windows and verify the logged
`boss-shots`/`boss-beams` counts before describing the run as an attack test.
Movement runs may cross rooms; the parser still requires the requested starting
room and rejects physical input.

These live here because they *are* the gameplay tests. Nothing past the title
screen is reachable without a button press, and synthetic key events do not reach
the emulated pad, so every result in this project that involves a level being
played came from one of these files. Which also means gameplay is measurable
**without** a person present -- worth stating plainly, because this port's notes
managed to claim the opposite more than once while this directory sat here. Keeping them only in the emulator's data
directory meant a reinstall lost the ability to reproduce any of it.

| File | What it does |
| --- | --- |
| `prologue-soak.txt` | Resume the save and play the Prologue for five minutes, walking and jumping, so a memory trace samples a level under load. |
| `hw-prologue.txt` | **Hardware-timed.** Reaches a level and plays it, for a frame-cost measurement. The other two files here are emulator-timed and cannot work on a console: their taps land at t=5..27s, and on hardware `DONE LOADING` is around 73s wall with t=0 at the game's first input poll (~23s wall), so the title screen does not appear until roughly t=50s. Every press would arrive before there was a menu to receive it. |
| `death-respawn.txt` | **Works.** Walks and climbs out of the Prologue's first room and dies repeatedly on real hazards — 12 deaths in one run, which is the collision trigger `DeathTest` cannot cover. The death/respawn path is now exercised deterministically by `ux0:data/Celeste/autodie.txt` instead (see `src/contenthook/DeathTest.cs`), which needs no level geometry. This file is kept as the traversal problem it actually is, and says why in its header. Meant to reach a death and a respawn, a path the port has only ever exercised by accident. It now clears the obstacle that stopped two earlier drafts, but never leaves the Prologue's first room — which probably has no hazard in it, so room traversal is the thing to solve before a death is reachable at all. |

Write these against the state probe, not against screenshots. It reports the
player's position and speed and the game's own death counter:

```
[probe] Level ... room='0' deaths=1 t=42s pos=132,168 spd=17,0
```

`spd` is what separates "the button never arrived" from "the button arrived and
the character is against a wall" — two failures that look identical from outside,
and the reason two hand-written drafts of the death script failed silently. `pos`
says how far a change actually got you; `deaths` is the game's own counter and is
the only real answer to "did it die".

The port logs what it loaded, including whether a script was too long for it:

```
autoinput: replaying 145 scripted press(es) from ux0:data/Celeste/autoinput.txt, last at t=303.0s
autoinput: TRUNCATED -- 64 presses held, 81 more in the file were dropped.
```

That warning exists because it happened: the soak below is 145 presses, the
parser held 64, and the last two and a half minutes of a "five-minute soak" ran
with no input at all while its header claimed otherwise. Any conclusion drawn
from a truncated run is about an idle game.
