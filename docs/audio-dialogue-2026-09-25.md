# First-line dialogue audio

The native FMOD build started short dialogue lines while their voice samples were
still loading. In an actual `CH0_GRANNY` conversation, Madeline's entire opening
line produced zero audio; her second line played normally. The portrait metadata
and sound-event lookup were valid in this reproduction.

`DialogueVoiceWait.cs` wraps the supplied game's `Textbox.EaseOpen` iterator at
runtime. The box opens normally, then yields frames until its active voice's
samples finish loading before returning control to text progression. It adds no
sample-load references and keeps the existing bounded audio residency policy.
Warm voices add no frame. Errors continue immediately; a five-second timeout
prevents a failed load from trapping a conversation. Synchronous `SkipToPage`
calls bypass the wait because they do not advance the audio system.

Cold loads remain visible as a brief hold before the words appear. This run waited
2,487 ms for Madeline and 602 ms for Granny. Rendering and audio updates continued
during those waits. No banks, FMOD modules, graphics settings or physics changed.
The hook covers full `Textbox` conversations; `MiniTextbox` is unchanged.

## Hardware comparison

Both runs used the same executable and managed assembly, the same installed
FADPCM banks, and a debug-slot conversation in City room `6`. The original
conversation text came from the owner's installation. Story callbacks were
omitted and completed pages advanced automatically. `dialogue-voice.txt` was the
only treatment change. FMOD metering sampled the individual voice event, so music
could not count as working speech.

| First speaking turn | Wait disabled | Wait enabled |
| --- | --- | --- |
| Madeline | Silent throughout: 0/14 audible meter windows | 12/16 audible windows; first audio at 100 ms |
| Granny | First audio at 653 ms; 21/41 audible windows | First audio at 145 ms; 36/42 audible windows |
| Sample state when speaking began | Both still loading | Both loaded |

These measurements include mixer timing and the voice event's authored attack;
they are not a claim of zero-latency playback. Later turns played in both runs,
and both conversations completed. Normal saves, game settings and graphics
configuration were verified unchanged after each run. Frame captures showed the
normal City room after the conversation closed.

An isolated native probe also tested Madeline, Granny, Theo and Badeline. Waiting
for sample loading removed the cold-start loss; setting `dialogue_end` before
starting the event did not. Desktop FMOD played first turns with both original
Vorbis and converted FADPCM banks. This supports a cold-loading problem on the
device rather than missing voice assets or incorrect initial parameters.

## Validation and defaults

The hook checks the supplied method's hash and verifies the generated wrapper
before and after installation. Host checks cover opening-animation order, warm
and cold voices, timeout across clock wrap, skipping, cancellation and disposal.
All 28 existing performance-harness tests passed. The managed hook, game, setup
helper and VPK built; all three packaged binaries matched the tested archive.

New-install setup and the play configuration enable `dialogue-voice.txt`.
`debug-dialogue.txt` is an opt-in debug-save fixture, and voice metering runs only
with `fmod-trace.txt` present.

Evidence is under ignored `work/dialogue-20260924/`: the standalone
`native-20260925-004345` probe, successful `dialogue-off` and `dialogue-on` runs,
`dialogue-comparison.json`, and `candidate-wait/`. Two early fixture mistakes and
one established startup code-write stall were excluded, with cleanup and save
verification; none provided dialogue measurements.

The fix is installed and enabled on the Vita. Final normal startup passed with
the dialogue hook and all four existing camera hooks installed, no diagnostic
markers left, and ordinary saves/settings unchanged from the fresh backup.
Normal sleep was restored. The final readback is recorded in
`final-check-20260925-010109/verified.json` under the same work directory.
