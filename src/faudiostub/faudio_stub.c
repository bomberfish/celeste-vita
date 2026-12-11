/* FNA's song playback, stubbed.
 *
 * FNA reaches its music support through FAudio's XNA_* helpers. vitasdk has no
 * FAudio, and the port does not want one: Celeste plays every note through FMOD
 * (Audio.cs, the FMOD Studio banks), and the launcher already sets
 * FNA_AUDIO_DISABLE_SOUND=1 so FNA never brings up its own device.
 *
 * FNA still polls the song state from its media path, though, so a missing
 * module is not good enough -- XNA_GetSongEnded was the first thing to fail once
 * assembly loading started working. These have to answer, and the answers have
 * to be self-consistent, or FNA's MediaPlayer state machine waits forever for a
 * song that is never going to finish.
 *
 * The consistent story told here: no song can be played, so a song's duration is
 * zero and it has therefore always already ended. That keeps MediaPlayer moving
 * instead of blocking. Same rationale as src/steamstub: supply the shape the game
 * links against, and be honest in the implementation about doing nothing.
 *
 * If Celeste is ever made to use FNA for music instead of FMOD, this file is the
 * wrong answer and a real FAudio port becomes necessary.
 */

#include <stddef.h>
#include <stdint.h>

void
XNA_SongInit (void)
{
}

void
XNA_SongQuit (void)
{
}

/* Returns the song's duration in seconds. Nothing plays, so it is zero. */
float
XNA_PlaySong (const uint8_t *name)
{
	(void) name;
	return 0.0f;
}

void
XNA_StopSong (void)
{
}

void
XNA_PauseSong (void)
{
}

void
XNA_ResumeSong (void)
{
}

/* Non-zero means "the current song has finished".
 *
 * Always finished, which is the only answer consistent with a zero duration. The
 * alternative -- reporting a song as still playing -- would leave
 * MediaPlayer.IsRepeating loops and "wait for the track to end" paths spinning. */
uint32_t
XNA_GetSongEnded (void)
{
	return 1;
}

void
XNA_SetSongVolume (float volume)
{
	(void) volume;
}

void
XNA_EnableVisualization (uint32_t enable)
{
	(void) enable;
}

/* Visualization stays unavailable, so FNA does not ask for spectrum data. */
uint32_t
XNA_VisualizationEnabled (void)
{
	return 0;
}

/* Reached only if something enables visualization anyway. Clear both buffers
 * rather than leaving the caller's arrays untouched: FNA hands us managed arrays
 * and reads them straight back, and stale contents would render as noise. */
void
XNA_GetSongVisualizationData (float *frequencies, float *samples, uint32_t count)
{
	uint32_t i;

	if (frequencies != NULL)
		for (i = 0; i < count; i += 1)
			frequencies[i] = 0.0f;

	if (samples != NULL)
		for (i = 0; i < count; i += 1)
			samples[i] = 0.0f;
}
