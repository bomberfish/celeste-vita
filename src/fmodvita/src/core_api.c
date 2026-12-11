/* core_api.c -- the `fmod` (FMOD Core) exported ABI.
 *
 * Celeste calls NONE of these.  Its entire use of the core API is
 * FMOD.Studio.System.getLowLevelSystem() followed by the pure-managed
 * System.getRaw(), plus FMOD_SDL_Register on Linux only (a third module we do
 * not provide, and which the game only reaches when SDL_GetPlatform()=="Linux").
 * See docs/fmod-abi.md section 4.
 *
 * They are nonetheless all defined, because Mono resolves a P/Invoke lazily on
 * first call: a missing symbol becomes an EntryPointNotFoundException at an
 * arbitrary later moment rather than a clean startup failure.  Every one of them
 * returns FMOD_ERR_UNIMPLEMENTED -- an honest "this does not exist here" that the
 * FMOD C# wrapper surfaces as a RESULT the caller can test.  None of them
 * pretends to succeed, and none writes to its out-parameters (real FMOD does not
 * write them on failure either).
 *
 * This file is mechanically derived from the entry-point list in fmod.h; keep it
 * in sync with that header, which is itself checked against the decompiled
 * [DllImport] set.
 */

#include "fmod.h"
#include "fmodvita_internal.h"

/* One shared body.  Deliberately not a macro that logs on every call: some of
 * these could in principle be hit in a tight loop by modded code, and a log
 * flood would be worse than silence.  fv_core_unimpl() exists so a breakpoint
 * or a one-shot log can be added in exactly one place. */
static FMOD_RESULT fv_core_unimpl(void)
{
    return FMOD_ERR_UNIMPLEMENTED;
}

/* ---- FMOD_Channel ------------------------------------------------------- */
FMOD_RESULT FMOD_Channel_SetFrequency(FMOD_CHANNEL *channel, float frequency)
{
    (void)channel; (void)frequency;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_GetFrequency(FMOD_CHANNEL *channel, float *frequency)
{
    (void)channel; (void)frequency;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_SetPriority(FMOD_CHANNEL *channel, int priority)
{
    (void)channel; (void)priority;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_GetPriority(FMOD_CHANNEL *channel, int *priority)
{
    (void)channel; (void)priority;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_SetChannelGroup(FMOD_CHANNEL *channel, void *channelgroup)
{
    (void)channel; (void)channelgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_GetChannelGroup(FMOD_CHANNEL *channel, void **channelgroup)
{
    (void)channel; (void)channelgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_IsVirtual(FMOD_CHANNEL *channel, FMOD_BOOL *isvirtual)
{
    (void)channel; (void)isvirtual;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_GetCurrentSound(FMOD_CHANNEL *channel, void **sound)
{
    (void)channel; (void)sound;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_GetIndex(FMOD_CHANNEL *channel, int *index)
{
    (void)channel; (void)index;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_SetPosition(FMOD_CHANNEL *channel, unsigned int position, FMOD_TIMEUNIT postype)
{
    (void)channel; (void)position; (void)postype;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_GetPosition(FMOD_CHANNEL *channel, unsigned int *position, FMOD_TIMEUNIT postype)
{
    (void)channel; (void)position; (void)postype;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_SetMode(FMOD_CHANNEL *channel, FMOD_MODE mode)
{
    (void)channel; (void)mode;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_GetMode(FMOD_CHANNEL *channel, FMOD_MODE *mode)
{
    (void)channel; (void)mode;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_SetLoopCount(FMOD_CHANNEL *channel, int loopcount)
{
    (void)channel; (void)loopcount;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_GetLoopCount(FMOD_CHANNEL *channel, int *loopcount)
{
    (void)channel; (void)loopcount;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_SetLoopPoints(FMOD_CHANNEL *channel, unsigned int loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int loopend, FMOD_TIMEUNIT loopendtype)
{
    (void)channel; (void)loopstart; (void)loopstarttype; (void)loopend; (void)loopendtype;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_GetLoopPoints(FMOD_CHANNEL *channel, unsigned int *loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int *loopend, FMOD_TIMEUNIT loopendtype)
{
    (void)channel; (void)loopstart; (void)loopstarttype; (void)loopend; (void)loopendtype;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_SetUserData(FMOD_CHANNEL *channel, void *userdata)
{
    (void)channel; (void)userdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Channel_GetUserData(FMOD_CHANNEL *channel, void **userdata)
{
    (void)channel; (void)userdata;
    return fv_core_unimpl();
}

/* ---- FMOD_ChannelGroup -------------------------------------------------- */
FMOD_RESULT FMOD_ChannelGroup_Stop(FMOD_CHANNELGROUP *channelgroup)
{
    (void)channelgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetPaused(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL paused)
{
    (void)channelgroup; (void)paused;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetPaused(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL *paused)
{
    (void)channelgroup; (void)paused;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetVolume(FMOD_CHANNELGROUP *channelgroup, float *volume)
{
    (void)channelgroup; (void)volume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetVolumeRamp(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL ramp)
{
    (void)channelgroup; (void)ramp;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetVolumeRamp(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL *ramp)
{
    (void)channelgroup; (void)ramp;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetAudibility(FMOD_CHANNELGROUP *channelgroup, float *audibility)
{
    (void)channelgroup; (void)audibility;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetPitch(FMOD_CHANNELGROUP *channelgroup, float pitch)
{
    (void)channelgroup; (void)pitch;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetPitch(FMOD_CHANNELGROUP *channelgroup, float *pitch)
{
    (void)channelgroup; (void)pitch;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetMute(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL mute)
{
    (void)channelgroup; (void)mute;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetMute(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL *mute)
{
    (void)channelgroup; (void)mute;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetReverbProperties(FMOD_CHANNELGROUP *channelgroup, int instance, float wet)
{
    (void)channelgroup; (void)instance; (void)wet;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetReverbProperties(FMOD_CHANNELGROUP *channelgroup, int instance, float *wet)
{
    (void)channelgroup; (void)instance; (void)wet;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetLowPassGain(FMOD_CHANNELGROUP *channelgroup, float gain)
{
    (void)channelgroup; (void)gain;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetLowPassGain(FMOD_CHANNELGROUP *channelgroup, float *gain)
{
    (void)channelgroup; (void)gain;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetMode(FMOD_CHANNELGROUP *channelgroup, FMOD_MODE mode)
{
    (void)channelgroup; (void)mode;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetMode(FMOD_CHANNELGROUP *channelgroup, FMOD_MODE *mode)
{
    (void)channelgroup; (void)mode;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetCallback(FMOD_CHANNELGROUP *channelgroup, FMOD_CHANNEL_CALLBACK callback)
{
    (void)channelgroup; (void)callback;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_IsPlaying(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL *isplaying)
{
    (void)channelgroup; (void)isplaying;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetPan(FMOD_CHANNELGROUP *channelgroup, float pan)
{
    (void)channelgroup; (void)pan;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetMixLevelsOutput(FMOD_CHANNELGROUP *channelgroup, float frontleft, float frontright, float center, float lfe, float surroundleft, float surroundright, float backleft, float backright)
{
    (void)channelgroup; (void)frontleft; (void)frontright; (void)center; (void)lfe; (void)surroundleft; (void)surroundright; (void)backleft; (void)backright;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetMixLevelsInput(FMOD_CHANNELGROUP *channelgroup, float *levels, int numlevels)
{
    (void)channelgroup; (void)levels; (void)numlevels;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetMixMatrix(FMOD_CHANNELGROUP *channelgroup, float *matrix, int outchannels, int inchannels, int inchannel_hop)
{
    (void)channelgroup; (void)matrix; (void)outchannels; (void)inchannels; (void)inchannel_hop;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetMixMatrix(FMOD_CHANNELGROUP *channelgroup, float *matrix, int *outchannels, int *inchannels, int inchannel_hop)
{
    (void)channelgroup; (void)matrix; (void)outchannels; (void)inchannels; (void)inchannel_hop;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetDSPClock(FMOD_CHANNELGROUP *channelgroup, unsigned long long *dspclock, unsigned long long *parentclock)
{
    (void)channelgroup; (void)dspclock; (void)parentclock;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetDelay(FMOD_CHANNELGROUP *channelgroup, unsigned long long dspclock_start, unsigned long long dspclock_end, FMOD_BOOL stopchannels)
{
    (void)channelgroup; (void)dspclock_start; (void)dspclock_end; (void)stopchannels;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetDelay(FMOD_CHANNELGROUP *channelgroup, unsigned long long *dspclock_start, unsigned long long *dspclock_end, FMOD_BOOL *stopchannels)
{
    (void)channelgroup; (void)dspclock_start; (void)dspclock_end; (void)stopchannels;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_AddFadePoint(FMOD_CHANNELGROUP *channelgroup, unsigned long long dspclock, float volume)
{
    (void)channelgroup; (void)dspclock; (void)volume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetFadePointRamp(FMOD_CHANNELGROUP *channelgroup, unsigned long long dspclock, float volume)
{
    (void)channelgroup; (void)dspclock; (void)volume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_RemoveFadePoints(FMOD_CHANNELGROUP *channelgroup, unsigned long long dspclock_start, unsigned long long dspclock_end)
{
    (void)channelgroup; (void)dspclock_start; (void)dspclock_end;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetFadePoints(FMOD_CHANNELGROUP *channelgroup, unsigned int *numpoints, unsigned long long *point_dspclock, float *point_volume)
{
    (void)channelgroup; (void)numpoints; (void)point_dspclock; (void)point_volume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Set3DAttributes(FMOD_CHANNELGROUP *channelgroup, const FMOD_VECTOR *pos, const FMOD_VECTOR *vel, const FMOD_VECTOR *alt_pan_pos)
{
    (void)channelgroup; (void)pos; (void)vel; (void)alt_pan_pos;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Get3DAttributes(FMOD_CHANNELGROUP *channelgroup, FMOD_VECTOR *pos, FMOD_VECTOR *vel, FMOD_VECTOR *alt_pan_pos)
{
    (void)channelgroup; (void)pos; (void)vel; (void)alt_pan_pos;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Set3DMinMaxDistance(FMOD_CHANNELGROUP *channelgroup, float mindistance, float maxdistance)
{
    (void)channelgroup; (void)mindistance; (void)maxdistance;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Get3DMinMaxDistance(FMOD_CHANNELGROUP *channelgroup, float *mindistance, float *maxdistance)
{
    (void)channelgroup; (void)mindistance; (void)maxdistance;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Set3DConeSettings(FMOD_CHANNELGROUP *channelgroup, float insideconeangle, float outsideconeangle, float outsidevolume)
{
    (void)channelgroup; (void)insideconeangle; (void)outsideconeangle; (void)outsidevolume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Get3DConeSettings(FMOD_CHANNELGROUP *channelgroup, float *insideconeangle, float *outsideconeangle, float *outsidevolume)
{
    (void)channelgroup; (void)insideconeangle; (void)outsideconeangle; (void)outsidevolume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Set3DConeOrientation(FMOD_CHANNELGROUP *channelgroup, const FMOD_VECTOR *orientation)
{
    (void)channelgroup; (void)orientation;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Get3DConeOrientation(FMOD_CHANNELGROUP *channelgroup, FMOD_VECTOR *orientation)
{
    (void)channelgroup; (void)orientation;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Set3DCustomRolloff(FMOD_CHANNELGROUP *channelgroup, const FMOD_VECTOR *points, int numpoints)
{
    (void)channelgroup; (void)points; (void)numpoints;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Get3DCustomRolloff(FMOD_CHANNELGROUP *channelgroup, void **points, int *numpoints)
{
    (void)channelgroup; (void)points; (void)numpoints;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Set3DOcclusion(FMOD_CHANNELGROUP *channelgroup, float directocclusion, float reverbocclusion)
{
    (void)channelgroup; (void)directocclusion; (void)reverbocclusion;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Get3DOcclusion(FMOD_CHANNELGROUP *channelgroup, float *directocclusion, float *reverbocclusion)
{
    (void)channelgroup; (void)directocclusion; (void)reverbocclusion;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Set3DSpread(FMOD_CHANNELGROUP *channelgroup, float angle)
{
    (void)channelgroup; (void)angle;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Get3DSpread(FMOD_CHANNELGROUP *channelgroup, float *angle)
{
    (void)channelgroup; (void)angle;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Set3DLevel(FMOD_CHANNELGROUP *channelgroup, float level)
{
    (void)channelgroup; (void)level;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Get3DLevel(FMOD_CHANNELGROUP *channelgroup, float *level)
{
    (void)channelgroup; (void)level;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Set3DDopplerLevel(FMOD_CHANNELGROUP *channelgroup, float level)
{
    (void)channelgroup; (void)level;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Get3DDopplerLevel(FMOD_CHANNELGROUP *channelgroup, float *level)
{
    (void)channelgroup; (void)level;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Set3DDistanceFilter(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL custom, float customLevel, float centerFreq)
{
    (void)channelgroup; (void)custom; (void)customLevel; (void)centerFreq;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Get3DDistanceFilter(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL *custom, float *customLevel, float *centerFreq)
{
    (void)channelgroup; (void)custom; (void)customLevel; (void)centerFreq;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetSystemObject(FMOD_CHANNELGROUP *channelgroup, void **system)
{
    (void)channelgroup; (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetVolume(FMOD_CHANNELGROUP *channelgroup, float volume)
{
    (void)channelgroup; (void)volume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetDSP(FMOD_CHANNELGROUP *channelgroup, int index, void **dsp)
{
    (void)channelgroup; (void)index; (void)dsp;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_AddDSP(FMOD_CHANNELGROUP *channelgroup, int index, void *dsp)
{
    (void)channelgroup; (void)index; (void)dsp;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_RemoveDSP(FMOD_CHANNELGROUP *channelgroup, void *dsp)
{
    (void)channelgroup; (void)dsp;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetNumDSPs(FMOD_CHANNELGROUP *channelgroup, int *numdsps)
{
    (void)channelgroup; (void)numdsps;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetDSPIndex(FMOD_CHANNELGROUP *channelgroup, void *dsp, int index)
{
    (void)channelgroup; (void)dsp; (void)index;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetDSPIndex(FMOD_CHANNELGROUP *channelgroup, void *dsp, int *index)
{
    (void)channelgroup; (void)dsp; (void)index;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_SetUserData(FMOD_CHANNELGROUP *channelgroup, void *userdata)
{
    (void)channelgroup; (void)userdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetUserData(FMOD_CHANNELGROUP *channelgroup, void **userdata)
{
    (void)channelgroup; (void)userdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_Release(FMOD_CHANNELGROUP *channelgroup)
{
    (void)channelgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_AddGroup(FMOD_CHANNELGROUP *channelgroup, void *group, FMOD_BOOL propagatedspclock, void **connection)
{
    (void)channelgroup; (void)group; (void)propagatedspclock; (void)connection;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetNumGroups(FMOD_CHANNELGROUP *channelgroup, int *numgroups)
{
    (void)channelgroup; (void)numgroups;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetGroup(FMOD_CHANNELGROUP *channelgroup, int index, void **group)
{
    (void)channelgroup; (void)index; (void)group;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetParentGroup(FMOD_CHANNELGROUP *channelgroup, void **group)
{
    (void)channelgroup; (void)group;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetName(FMOD_CHANNELGROUP *channelgroup, void *name, int namelen)
{
    (void)channelgroup; (void)name; (void)namelen;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetNumChannels(FMOD_CHANNELGROUP *channelgroup, int *numchannels)
{
    (void)channelgroup; (void)numchannels;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_ChannelGroup_GetChannel(FMOD_CHANNELGROUP *channelgroup, int index, void **channel)
{
    (void)channelgroup; (void)index; (void)channel;
    return fv_core_unimpl();
}

/* ---- FMOD_DSP ----------------------------------------------------------- */
FMOD_RESULT FMOD_DSP_Release(FMOD_DSP *dsp)
{
    (void)dsp;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetSystemObject(FMOD_DSP *dsp, void **system)
{
    (void)dsp; (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_AddInput(FMOD_DSP *dsp, void *target, void **connection, FMOD_DSPCONNECTION_TYPE type)
{
    (void)dsp; (void)target; (void)connection; (void)type;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_DisconnectFrom(FMOD_DSP *dsp, void *target, void *connection)
{
    (void)dsp; (void)target; (void)connection;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_DisconnectAll(FMOD_DSP *dsp, FMOD_BOOL inputs, FMOD_BOOL outputs)
{
    (void)dsp; (void)inputs; (void)outputs;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetNumInputs(FMOD_DSP *dsp, int *numinputs)
{
    (void)dsp; (void)numinputs;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetNumOutputs(FMOD_DSP *dsp, int *numoutputs)
{
    (void)dsp; (void)numoutputs;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetInput(FMOD_DSP *dsp, int index, void **input, void **inputconnection)
{
    (void)dsp; (void)index; (void)input; (void)inputconnection;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetOutput(FMOD_DSP *dsp, int index, void **output, void **outputconnection)
{
    (void)dsp; (void)index; (void)output; (void)outputconnection;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_SetActive(FMOD_DSP *dsp, FMOD_BOOL active)
{
    (void)dsp; (void)active;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetActive(FMOD_DSP *dsp, FMOD_BOOL *active)
{
    (void)dsp; (void)active;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_SetBypass(FMOD_DSP *dsp, FMOD_BOOL bypass)
{
    (void)dsp; (void)bypass;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetBypass(FMOD_DSP *dsp, FMOD_BOOL *bypass)
{
    (void)dsp; (void)bypass;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_SetWetDryMix(FMOD_DSP *dsp, float prewet, float postwet, float dry)
{
    (void)dsp; (void)prewet; (void)postwet; (void)dry;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetWetDryMix(FMOD_DSP *dsp, float *prewet, float *postwet, float *dry)
{
    (void)dsp; (void)prewet; (void)postwet; (void)dry;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_SetChannelFormat(FMOD_DSP *dsp, FMOD_CHANNELMASK channelmask, int numchannels, FMOD_SPEAKERMODE source_speakermode)
{
    (void)dsp; (void)channelmask; (void)numchannels; (void)source_speakermode;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetChannelFormat(FMOD_DSP *dsp, FMOD_CHANNELMASK *channelmask, int *numchannels, FMOD_SPEAKERMODE *source_speakermode)
{
    (void)dsp; (void)channelmask; (void)numchannels; (void)source_speakermode;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetOutputChannelFormat(FMOD_DSP *dsp, FMOD_CHANNELMASK inmask, int inchannels, FMOD_SPEAKERMODE inspeakermode, FMOD_CHANNELMASK *outmask, int *outchannels, FMOD_SPEAKERMODE *outspeakermode)
{
    (void)dsp; (void)inmask; (void)inchannels; (void)inspeakermode; (void)outmask; (void)outchannels; (void)outspeakermode;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_Reset(FMOD_DSP *dsp)
{
    (void)dsp;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_SetParameterFloat(FMOD_DSP *dsp, int index, float value)
{
    (void)dsp; (void)index; (void)value;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_SetParameterInt(FMOD_DSP *dsp, int index, int value)
{
    (void)dsp; (void)index; (void)value;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_SetParameterBool(FMOD_DSP *dsp, int index, FMOD_BOOL value)
{
    (void)dsp; (void)index; (void)value;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_SetParameterData(FMOD_DSP *dsp, int index, void *data, unsigned int length)
{
    (void)dsp; (void)index; (void)data; (void)length;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetParameterFloat(FMOD_DSP *dsp, int index, float *value, void *valuestr, int valuestrlen)
{
    (void)dsp; (void)index; (void)value; (void)valuestr; (void)valuestrlen;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetParameterInt(FMOD_DSP *dsp, int index, int *value, void *valuestr, int valuestrlen)
{
    (void)dsp; (void)index; (void)value; (void)valuestr; (void)valuestrlen;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetParameterBool(FMOD_DSP *dsp, int index, FMOD_BOOL *value, void *valuestr, int valuestrlen)
{
    (void)dsp; (void)index; (void)value; (void)valuestr; (void)valuestrlen;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetParameterData(FMOD_DSP *dsp, int index, void **data, unsigned int *length, void *valuestr, int valuestrlen)
{
    (void)dsp; (void)index; (void)data; (void)length; (void)valuestr; (void)valuestrlen;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetNumParameters(FMOD_DSP *dsp, int *numparams)
{
    (void)dsp; (void)numparams;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetParameterInfo(FMOD_DSP *dsp, int index, void **desc)
{
    (void)dsp; (void)index; (void)desc;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetDataParameterIndex(FMOD_DSP *dsp, int datatype, int *index)
{
    (void)dsp; (void)datatype; (void)index;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_ShowConfigDialog(FMOD_DSP *dsp, void *hwnd, FMOD_BOOL show)
{
    (void)dsp; (void)hwnd; (void)show;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetInfo(FMOD_DSP *dsp, void *name, unsigned int *version, int *channels, int *configwidth, int *configheight)
{
    (void)dsp; (void)name; (void)version; (void)channels; (void)configwidth; (void)configheight;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetType(FMOD_DSP *dsp, FMOD_DSP_TYPE *type)
{
    (void)dsp; (void)type;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetIdle(FMOD_DSP *dsp, FMOD_BOOL *idle)
{
    (void)dsp; (void)idle;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_SetUserData(FMOD_DSP *dsp, void *userdata)
{
    (void)dsp; (void)userdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetUserData(FMOD_DSP *dsp, void **userdata)
{
    (void)dsp; (void)userdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_SetMeteringEnabled(FMOD_DSP *dsp, FMOD_BOOL inputEnabled, FMOD_BOOL outputEnabled)
{
    (void)dsp; (void)inputEnabled; (void)outputEnabled;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetMeteringEnabled(FMOD_DSP *dsp, FMOD_BOOL *inputEnabled, FMOD_BOOL *outputEnabled)
{
    (void)dsp; (void)inputEnabled; (void)outputEnabled;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetMeteringInfo(FMOD_DSP *dsp, FMOD_DSP_METERING_INFO *inputInfo, FMOD_DSP_METERING_INFO *outputInfo)
{
    (void)dsp; (void)inputInfo; (void)outputInfo;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSP_GetCPUUsage(FMOD_DSP *dsp, unsigned int *exclusive, unsigned int *inclusive)
{
    (void)dsp; (void)exclusive; (void)inclusive;
    return fv_core_unimpl();
}

/* ---- FMOD_DSPConnection ------------------------------------------------- */
FMOD_RESULT FMOD_DSPConnection_GetInput(FMOD_DSPCONNECTION *dspconnection, void **input)
{
    (void)dspconnection; (void)input;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSPConnection_GetOutput(FMOD_DSPCONNECTION *dspconnection, void **output)
{
    (void)dspconnection; (void)output;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSPConnection_SetMix(FMOD_DSPCONNECTION *dspconnection, float volume)
{
    (void)dspconnection; (void)volume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSPConnection_GetMix(FMOD_DSPCONNECTION *dspconnection, float *volume)
{
    (void)dspconnection; (void)volume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSPConnection_SetMixMatrix(FMOD_DSPCONNECTION *dspconnection, float *matrix, int outchannels, int inchannels, int inchannel_hop)
{
    (void)dspconnection; (void)matrix; (void)outchannels; (void)inchannels; (void)inchannel_hop;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSPConnection_GetMixMatrix(FMOD_DSPCONNECTION *dspconnection, float *matrix, int *outchannels, int *inchannels, int inchannel_hop)
{
    (void)dspconnection; (void)matrix; (void)outchannels; (void)inchannels; (void)inchannel_hop;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSPConnection_GetType(FMOD_DSPCONNECTION *dspconnection, FMOD_DSPCONNECTION_TYPE *type)
{
    (void)dspconnection; (void)type;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSPConnection_SetUserData(FMOD_DSPCONNECTION *dspconnection, void *userdata)
{
    (void)dspconnection; (void)userdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_DSPConnection_GetUserData(FMOD_DSPCONNECTION *dspconnection, void **userdata)
{
    (void)dspconnection; (void)userdata;
    return fv_core_unimpl();
}

/* ---- FMOD_Debug --------------------------------------------------------- */
FMOD_RESULT FMOD_Debug_Initialize(FMOD_DEBUG_FLAGS flags, FMOD_DEBUG_MODE mode, FMOD_DEBUG_CALLBACK callback, const char *filename)
{
    (void)flags; (void)mode; (void)callback; (void)filename;
    return fv_core_unimpl();
}

/* ---- FMOD_Geometry ------------------------------------------------------ */
FMOD_RESULT FMOD_Geometry_Release(FMOD_GEOMETRY *geometry)
{
    (void)geometry;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_AddPolygon(FMOD_GEOMETRY *geometry, float directocclusion, float reverbocclusion, FMOD_BOOL doublesided, int numvertices, FMOD_VECTOR *vertices, int *polygonindex)
{
    (void)geometry; (void)directocclusion; (void)reverbocclusion; (void)doublesided; (void)numvertices; (void)vertices; (void)polygonindex;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_GetNumPolygons(FMOD_GEOMETRY *geometry, int *numpolygons)
{
    (void)geometry; (void)numpolygons;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_GetMaxPolygons(FMOD_GEOMETRY *geometry, int *maxpolygons, int *maxvertices)
{
    (void)geometry; (void)maxpolygons; (void)maxvertices;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_GetPolygonNumVertices(FMOD_GEOMETRY *geometry, int index, int *numvertices)
{
    (void)geometry; (void)index; (void)numvertices;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_SetPolygonVertex(FMOD_GEOMETRY *geometry, int index, int vertexindex, const FMOD_VECTOR *vertex)
{
    (void)geometry; (void)index; (void)vertexindex; (void)vertex;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_GetPolygonVertex(FMOD_GEOMETRY *geometry, int index, int vertexindex, FMOD_VECTOR *vertex)
{
    (void)geometry; (void)index; (void)vertexindex; (void)vertex;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_SetPolygonAttributes(FMOD_GEOMETRY *geometry, int index, float directocclusion, float reverbocclusion, FMOD_BOOL doublesided)
{
    (void)geometry; (void)index; (void)directocclusion; (void)reverbocclusion; (void)doublesided;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_GetPolygonAttributes(FMOD_GEOMETRY *geometry, int index, float *directocclusion, float *reverbocclusion, FMOD_BOOL *doublesided)
{
    (void)geometry; (void)index; (void)directocclusion; (void)reverbocclusion; (void)doublesided;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_SetActive(FMOD_GEOMETRY *geometry, FMOD_BOOL active)
{
    (void)geometry; (void)active;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_GetActive(FMOD_GEOMETRY *geometry, FMOD_BOOL *active)
{
    (void)geometry; (void)active;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_SetRotation(FMOD_GEOMETRY *geometry, const FMOD_VECTOR *forward, const FMOD_VECTOR *up)
{
    (void)geometry; (void)forward; (void)up;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_GetRotation(FMOD_GEOMETRY *geometry, FMOD_VECTOR *forward, FMOD_VECTOR *up)
{
    (void)geometry; (void)forward; (void)up;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_SetPosition(FMOD_GEOMETRY *geometry, const FMOD_VECTOR *position)
{
    (void)geometry; (void)position;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_GetPosition(FMOD_GEOMETRY *geometry, FMOD_VECTOR *position)
{
    (void)geometry; (void)position;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_SetScale(FMOD_GEOMETRY *geometry, const FMOD_VECTOR *scale)
{
    (void)geometry; (void)scale;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_GetScale(FMOD_GEOMETRY *geometry, FMOD_VECTOR *scale)
{
    (void)geometry; (void)scale;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_Save(FMOD_GEOMETRY *geometry, void *data, int *datasize)
{
    (void)geometry; (void)data; (void)datasize;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_SetUserData(FMOD_GEOMETRY *geometry, void *userdata)
{
    (void)geometry; (void)userdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Geometry_GetUserData(FMOD_GEOMETRY *geometry, void **userdata)
{
    (void)geometry; (void)userdata;
    return fv_core_unimpl();
}

/* ---- FMOD_Memory -------------------------------------------------------- */
FMOD_RESULT FMOD_Memory_Initialize(void *poolmem, int poollen, FMOD_MEMORY_ALLOC_CALLBACK useralloc, FMOD_MEMORY_REALLOC_CALLBACK userrealloc, FMOD_MEMORY_FREE_CALLBACK userfree, FMOD_MEMORY_TYPE memtypeflags)
{
    (void)poolmem; (void)poollen; (void)useralloc; (void)userrealloc; (void)userfree; (void)memtypeflags;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Memory_GetStats(int *currentalloced, int *maxalloced, FMOD_BOOL blocking)
{
    (void)currentalloced; (void)maxalloced; (void)blocking;
    return fv_core_unimpl();
}

/* ---- FMOD_Reverb3D ------------------------------------------------------ */
FMOD_RESULT FMOD_Reverb3D_Release(FMOD_REVERB3D *reverb)
{
    (void)reverb;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Reverb3D_Set3DAttributes(FMOD_REVERB3D *reverb, const FMOD_VECTOR *position, float mindistance, float maxdistance)
{
    (void)reverb; (void)position; (void)mindistance; (void)maxdistance;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Reverb3D_Get3DAttributes(FMOD_REVERB3D *reverb, const FMOD_VECTOR *position, float *mindistance, float *maxdistance)
{
    (void)reverb; (void)position; (void)mindistance; (void)maxdistance;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Reverb3D_SetProperties(FMOD_REVERB3D *reverb, FMOD_REVERB_PROPERTIES *properties)
{
    (void)reverb; (void)properties;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Reverb3D_GetProperties(FMOD_REVERB3D *reverb, FMOD_REVERB_PROPERTIES *properties)
{
    (void)reverb; (void)properties;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Reverb3D_SetActive(FMOD_REVERB3D *reverb, FMOD_BOOL active)
{
    (void)reverb; (void)active;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Reverb3D_GetActive(FMOD_REVERB3D *reverb, FMOD_BOOL *active)
{
    (void)reverb; (void)active;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Reverb3D_SetUserData(FMOD_REVERB3D *reverb, void *userdata)
{
    (void)reverb; (void)userdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Reverb3D_GetUserData(FMOD_REVERB3D *reverb, void **userdata)
{
    (void)reverb; (void)userdata;
    return fv_core_unimpl();
}

/* ---- FMOD_Sound --------------------------------------------------------- */
FMOD_RESULT FMOD_Sound_Release(FMOD_SOUND *sound)
{
    (void)sound;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetSystemObject(FMOD_SOUND *sound, void **system)
{
    (void)sound; (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_Lock(FMOD_SOUND *sound, unsigned int offset, unsigned int length, void **ptr1, void **ptr2, unsigned int *len1, unsigned int *len2)
{
    (void)sound; (void)offset; (void)length; (void)ptr1; (void)ptr2; (void)len1; (void)len2;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_Unlock(FMOD_SOUND *sound, void *ptr1, void *ptr2, unsigned int len1, unsigned int len2)
{
    (void)sound; (void)ptr1; (void)ptr2; (void)len1; (void)len2;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_SetDefaults(FMOD_SOUND *sound, float frequency, int priority)
{
    (void)sound; (void)frequency; (void)priority;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetDefaults(FMOD_SOUND *sound, float *frequency, int *priority)
{
    (void)sound; (void)frequency; (void)priority;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_Set3DMinMaxDistance(FMOD_SOUND *sound, float min, float max)
{
    (void)sound; (void)min; (void)max;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_Get3DMinMaxDistance(FMOD_SOUND *sound, float *min, float *max)
{
    (void)sound; (void)min; (void)max;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_Set3DConeSettings(FMOD_SOUND *sound, float insideconeangle, float outsideconeangle, float outsidevolume)
{
    (void)sound; (void)insideconeangle; (void)outsideconeangle; (void)outsidevolume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_Get3DConeSettings(FMOD_SOUND *sound, float *insideconeangle, float *outsideconeangle, float *outsidevolume)
{
    (void)sound; (void)insideconeangle; (void)outsideconeangle; (void)outsidevolume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_Set3DCustomRolloff(FMOD_SOUND *sound, const FMOD_VECTOR *points, int numpoints)
{
    (void)sound; (void)points; (void)numpoints;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_Get3DCustomRolloff(FMOD_SOUND *sound, void **points, int *numpoints)
{
    (void)sound; (void)points; (void)numpoints;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetSubSound(FMOD_SOUND *sound, int index, void **subsound)
{
    (void)sound; (void)index; (void)subsound;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetSubSoundParent(FMOD_SOUND *sound, void **parentsound)
{
    (void)sound; (void)parentsound;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetName(FMOD_SOUND *sound, void *name, int namelen)
{
    (void)sound; (void)name; (void)namelen;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetLength(FMOD_SOUND *sound, unsigned int *length, FMOD_TIMEUNIT lengthtype)
{
    (void)sound; (void)length; (void)lengthtype;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetFormat(FMOD_SOUND *sound, FMOD_SOUND_TYPE *type, FMOD_SOUND_FORMAT *format, int *channels, int *bits)
{
    (void)sound; (void)type; (void)format; (void)channels; (void)bits;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetNumSubSounds(FMOD_SOUND *sound, int *numsubsounds)
{
    (void)sound; (void)numsubsounds;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetNumTags(FMOD_SOUND *sound, int *numtags, int *numtagsupdated)
{
    (void)sound; (void)numtags; (void)numtagsupdated;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetTag(FMOD_SOUND *sound, const char *name, int index, FMOD_TAG *tag)
{
    (void)sound; (void)name; (void)index; (void)tag;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetOpenState(FMOD_SOUND *sound, FMOD_OPENSTATE *openstate, unsigned int *percentbuffered, FMOD_BOOL *starving, FMOD_BOOL *diskbusy)
{
    (void)sound; (void)openstate; (void)percentbuffered; (void)starving; (void)diskbusy;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_ReadData(FMOD_SOUND *sound, void *buffer, unsigned int length, unsigned int *read)
{
    (void)sound; (void)buffer; (void)length; (void)read;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_SeekData(FMOD_SOUND *sound, unsigned int pcm)
{
    (void)sound; (void)pcm;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_SetSoundGroup(FMOD_SOUND *sound, void *soundgroup)
{
    (void)sound; (void)soundgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetSoundGroup(FMOD_SOUND *sound, void **soundgroup)
{
    (void)sound; (void)soundgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetNumSyncPoints(FMOD_SOUND *sound, int *numsyncpoints)
{
    (void)sound; (void)numsyncpoints;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetSyncPoint(FMOD_SOUND *sound, int index, void **point)
{
    (void)sound; (void)index; (void)point;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetSyncPointInfo(FMOD_SOUND *sound, void *point, void *name, int namelen, unsigned int *offset, FMOD_TIMEUNIT offsettype)
{
    (void)sound; (void)point; (void)name; (void)namelen; (void)offset; (void)offsettype;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_AddSyncPoint(FMOD_SOUND *sound, unsigned int offset, FMOD_TIMEUNIT offsettype, const char *name, void **point)
{
    (void)sound; (void)offset; (void)offsettype; (void)name; (void)point;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_DeleteSyncPoint(FMOD_SOUND *sound, void *point)
{
    (void)sound; (void)point;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_SetMode(FMOD_SOUND *sound, FMOD_MODE mode)
{
    (void)sound; (void)mode;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetMode(FMOD_SOUND *sound, FMOD_MODE *mode)
{
    (void)sound; (void)mode;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_SetLoopCount(FMOD_SOUND *sound, int loopcount)
{
    (void)sound; (void)loopcount;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetLoopCount(FMOD_SOUND *sound, int *loopcount)
{
    (void)sound; (void)loopcount;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_SetLoopPoints(FMOD_SOUND *sound, unsigned int loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int loopend, FMOD_TIMEUNIT loopendtype)
{
    (void)sound; (void)loopstart; (void)loopstarttype; (void)loopend; (void)loopendtype;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetLoopPoints(FMOD_SOUND *sound, unsigned int *loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int *loopend, FMOD_TIMEUNIT loopendtype)
{
    (void)sound; (void)loopstart; (void)loopstarttype; (void)loopend; (void)loopendtype;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetMusicNumChannels(FMOD_SOUND *sound, int *numchannels)
{
    (void)sound; (void)numchannels;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_SetMusicChannelVolume(FMOD_SOUND *sound, int channel, float volume)
{
    (void)sound; (void)channel; (void)volume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetMusicChannelVolume(FMOD_SOUND *sound, int channel, float *volume)
{
    (void)sound; (void)channel; (void)volume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_SetMusicSpeed(FMOD_SOUND *sound, float speed)
{
    (void)sound; (void)speed;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetMusicSpeed(FMOD_SOUND *sound, float *speed)
{
    (void)sound; (void)speed;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_SetUserData(FMOD_SOUND *sound, void *userdata)
{
    (void)sound; (void)userdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_Sound_GetUserData(FMOD_SOUND *sound, void **userdata)
{
    (void)sound; (void)userdata;
    return fv_core_unimpl();
}

/* ---- FMOD_SoundGroup ---------------------------------------------------- */
FMOD_RESULT FMOD_SoundGroup_Release(FMOD_SOUNDGROUP *soundgroup)
{
    (void)soundgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_GetSystemObject(FMOD_SOUNDGROUP *soundgroup, void **system)
{
    (void)soundgroup; (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_SetMaxAudible(FMOD_SOUNDGROUP *soundgroup, int maxaudible)
{
    (void)soundgroup; (void)maxaudible;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_GetMaxAudible(FMOD_SOUNDGROUP *soundgroup, int *maxaudible)
{
    (void)soundgroup; (void)maxaudible;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_SetMaxAudibleBehavior(FMOD_SOUNDGROUP *soundgroup, FMOD_SOUNDGROUP_BEHAVIOR behavior)
{
    (void)soundgroup; (void)behavior;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_GetMaxAudibleBehavior(FMOD_SOUNDGROUP *soundgroup, FMOD_SOUNDGROUP_BEHAVIOR *behavior)
{
    (void)soundgroup; (void)behavior;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_SetMuteFadeSpeed(FMOD_SOUNDGROUP *soundgroup, float speed)
{
    (void)soundgroup; (void)speed;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_GetMuteFadeSpeed(FMOD_SOUNDGROUP *soundgroup, float *speed)
{
    (void)soundgroup; (void)speed;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_SetVolume(FMOD_SOUNDGROUP *soundgroup, float volume)
{
    (void)soundgroup; (void)volume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_GetVolume(FMOD_SOUNDGROUP *soundgroup, float *volume)
{
    (void)soundgroup; (void)volume;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_Stop(FMOD_SOUNDGROUP *soundgroup)
{
    (void)soundgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_GetName(FMOD_SOUNDGROUP *soundgroup, void *name, int namelen)
{
    (void)soundgroup; (void)name; (void)namelen;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_GetNumSounds(FMOD_SOUNDGROUP *soundgroup, int *numsounds)
{
    (void)soundgroup; (void)numsounds;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_GetSound(FMOD_SOUNDGROUP *soundgroup, int index, void **sound)
{
    (void)soundgroup; (void)index; (void)sound;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_GetNumPlaying(FMOD_SOUNDGROUP *soundgroup, int *numplaying)
{
    (void)soundgroup; (void)numplaying;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_SetUserData(FMOD_SOUNDGROUP *soundgroup, void *userdata)
{
    (void)soundgroup; (void)userdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_SoundGroup_GetUserData(FMOD_SOUNDGROUP *soundgroup, void **userdata)
{
    (void)soundgroup; (void)userdata;
    return fv_core_unimpl();
}

/* ---- FMOD_System -------------------------------------------------------- */
FMOD_RESULT FMOD_System_Create(void **system)
{
    (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_Release(FMOD_SYSTEM *system)
{
    (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetOutput(FMOD_SYSTEM *system, FMOD_OUTPUTTYPE output)
{
    (void)system; (void)output;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetOutput(FMOD_SYSTEM *system, FMOD_OUTPUTTYPE *output)
{
    (void)system; (void)output;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetNumDrivers(FMOD_SYSTEM *system, int *numdrivers)
{
    (void)system; (void)numdrivers;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetDriverInfo(FMOD_SYSTEM *system, int id, void *name, int namelen, FMOD_GUID *guid, int *systemrate, FMOD_SPEAKERMODE *speakermode, int *speakermodechannels)
{
    (void)system; (void)id; (void)name; (void)namelen; (void)guid; (void)systemrate; (void)speakermode; (void)speakermodechannels;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetDriver(FMOD_SYSTEM *system, int driver)
{
    (void)system; (void)driver;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetDriver(FMOD_SYSTEM *system, int *driver)
{
    (void)system; (void)driver;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetSoftwareChannels(FMOD_SYSTEM *system, int numsoftwarechannels)
{
    (void)system; (void)numsoftwarechannels;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetSoftwareChannels(FMOD_SYSTEM *system, int *numsoftwarechannels)
{
    (void)system; (void)numsoftwarechannels;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetSoftwareFormat(FMOD_SYSTEM *system, int samplerate, FMOD_SPEAKERMODE speakermode, int numrawspeakers)
{
    (void)system; (void)samplerate; (void)speakermode; (void)numrawspeakers;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetSoftwareFormat(FMOD_SYSTEM *system, int *samplerate, FMOD_SPEAKERMODE *speakermode, int *numrawspeakers)
{
    (void)system; (void)samplerate; (void)speakermode; (void)numrawspeakers;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetDSPBufferSize(FMOD_SYSTEM *system, unsigned int bufferlength, int numbuffers)
{
    (void)system; (void)bufferlength; (void)numbuffers;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetDSPBufferSize(FMOD_SYSTEM *system, unsigned int *bufferlength, int *numbuffers)
{
    (void)system; (void)bufferlength; (void)numbuffers;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetFileSystem(FMOD_SYSTEM *system, FMOD_FILE_OPENCALLBACK useropen, FMOD_FILE_CLOSECALLBACK userclose, FMOD_FILE_READCALLBACK userread, FMOD_FILE_SEEKCALLBACK userseek, FMOD_FILE_ASYNCREADCALLBACK userasyncread, FMOD_FILE_ASYNCCANCELCALLBACK userasynccancel, int blockalign)
{
    (void)system; (void)useropen; (void)userclose; (void)userread; (void)userseek; (void)userasyncread; (void)userasynccancel; (void)blockalign;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_AttachFileSystem(FMOD_SYSTEM *system, FMOD_FILE_OPENCALLBACK useropen, FMOD_FILE_CLOSECALLBACK userclose, FMOD_FILE_READCALLBACK userread, FMOD_FILE_SEEKCALLBACK userseek)
{
    (void)system; (void)useropen; (void)userclose; (void)userread; (void)userseek;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetPluginPath(FMOD_SYSTEM *system, const char *path)
{
    (void)system; (void)path;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_LoadPlugin(FMOD_SYSTEM *system, const char *filename, unsigned int *handle, unsigned int priority)
{
    (void)system; (void)filename; (void)handle; (void)priority;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_UnloadPlugin(FMOD_SYSTEM *system, unsigned int handle)
{
    (void)system; (void)handle;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetNumNestedPlugins(FMOD_SYSTEM *system, unsigned int handle, int *count)
{
    (void)system; (void)handle; (void)count;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetNestedPlugin(FMOD_SYSTEM *system, unsigned int handle, int index, unsigned int *nestedhandle)
{
    (void)system; (void)handle; (void)index; (void)nestedhandle;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetNumPlugins(FMOD_SYSTEM *system, FMOD_PLUGINTYPE plugintype, int *numplugins)
{
    (void)system; (void)plugintype; (void)numplugins;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetPluginHandle(FMOD_SYSTEM *system, FMOD_PLUGINTYPE plugintype, int index, unsigned int *handle)
{
    (void)system; (void)plugintype; (void)index; (void)handle;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetPluginInfo(FMOD_SYSTEM *system, unsigned int handle, FMOD_PLUGINTYPE *plugintype, void *name, int namelen, unsigned int *version)
{
    (void)system; (void)handle; (void)plugintype; (void)name; (void)namelen; (void)version;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_CreateDSPByPlugin(FMOD_SYSTEM *system, unsigned int handle, void **dsp)
{
    (void)system; (void)handle; (void)dsp;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetOutputByPlugin(FMOD_SYSTEM *system, unsigned int handle)
{
    (void)system; (void)handle;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetOutputByPlugin(FMOD_SYSTEM *system, unsigned int *handle)
{
    (void)system; (void)handle;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetDSPInfoByPlugin(FMOD_SYSTEM *system, unsigned int handle, void **description)
{
    (void)system; (void)handle; (void)description;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_RegisterDSP(FMOD_SYSTEM *system, FMOD_DSP_DESCRIPTION *description, unsigned int *handle)
{
    (void)system; (void)description; (void)handle;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_Init(FMOD_SYSTEM *system, int maxchannels, FMOD_INITFLAGS flags, void *extradriverdata)
{
    (void)system; (void)maxchannels; (void)flags; (void)extradriverdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_Close(FMOD_SYSTEM *system)
{
    (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_Update(FMOD_SYSTEM *system)
{
    (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetAdvancedSettings(FMOD_SYSTEM *system, FMOD_ADVANCEDSETTINGS *settings)
{
    (void)system; (void)settings;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetAdvancedSettings(FMOD_SYSTEM *system, FMOD_ADVANCEDSETTINGS *settings)
{
    (void)system; (void)settings;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_Set3DRolloffCallback(FMOD_SYSTEM *system, FMOD_CB_3D_ROLLOFFCALLBACK callback)
{
    (void)system; (void)callback;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_MixerSuspend(FMOD_SYSTEM *system)
{
    (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_MixerResume(FMOD_SYSTEM *system)
{
    (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetDefaultMixMatrix(FMOD_SYSTEM *system, FMOD_SPEAKERMODE sourcespeakermode, FMOD_SPEAKERMODE targetspeakermode, float *matrix, int matrixhop)
{
    (void)system; (void)sourcespeakermode; (void)targetspeakermode; (void)matrix; (void)matrixhop;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetSpeakerModeChannels(FMOD_SYSTEM *system, FMOD_SPEAKERMODE mode, int *channels)
{
    (void)system; (void)mode; (void)channels;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetCallback(FMOD_SYSTEM *system, FMOD_SYSTEM_CALLBACK callback, FMOD_SYSTEM_CALLBACK_TYPE callbackmask)
{
    (void)system; (void)callback; (void)callbackmask;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetSpeakerPosition(FMOD_SYSTEM *system, FMOD_SPEAKER speaker, float x, float y, FMOD_BOOL active)
{
    (void)system; (void)speaker; (void)x; (void)y; (void)active;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetSpeakerPosition(FMOD_SYSTEM *system, FMOD_SPEAKER speaker, float *x, float *y, FMOD_BOOL *active)
{
    (void)system; (void)speaker; (void)x; (void)y; (void)active;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_Set3DSettings(FMOD_SYSTEM *system, float dopplerscale, float distancefactor, float rolloffscale)
{
    (void)system; (void)dopplerscale; (void)distancefactor; (void)rolloffscale;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_Get3DSettings(FMOD_SYSTEM *system, float *dopplerscale, float *distancefactor, float *rolloffscale)
{
    (void)system; (void)dopplerscale; (void)distancefactor; (void)rolloffscale;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_Set3DNumListeners(FMOD_SYSTEM *system, int numlisteners)
{
    (void)system; (void)numlisteners;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_Get3DNumListeners(FMOD_SYSTEM *system, int *numlisteners)
{
    (void)system; (void)numlisteners;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_Set3DListenerAttributes(FMOD_SYSTEM *system, int listener, const FMOD_VECTOR *pos, const FMOD_VECTOR *vel, const FMOD_VECTOR *forward, const FMOD_VECTOR *up)
{
    (void)system; (void)listener; (void)pos; (void)vel; (void)forward; (void)up;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_Get3DListenerAttributes(FMOD_SYSTEM *system, int listener, FMOD_VECTOR *pos, FMOD_VECTOR *vel, FMOD_VECTOR *forward, FMOD_VECTOR *up)
{
    (void)system; (void)listener; (void)pos; (void)vel; (void)forward; (void)up;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetStreamBufferSize(FMOD_SYSTEM *system, unsigned int filebuffersize, FMOD_TIMEUNIT filebuffersizetype)
{
    (void)system; (void)filebuffersize; (void)filebuffersizetype;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetStreamBufferSize(FMOD_SYSTEM *system, unsigned int *filebuffersize, FMOD_TIMEUNIT *filebuffersizetype)
{
    (void)system; (void)filebuffersize; (void)filebuffersizetype;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetVersion(FMOD_SYSTEM *system, unsigned int *version)
{
    (void)system; (void)version;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetOutputHandle(FMOD_SYSTEM *system, void **handle)
{
    (void)system; (void)handle;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetChannelsPlaying(FMOD_SYSTEM *system, int *channels, int *realchannels)
{
    (void)system; (void)channels; (void)realchannels;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetCPUUsage(FMOD_SYSTEM *system, float *dsp, float *stream, float *geometry, float *update, float *total)
{
    (void)system; (void)dsp; (void)stream; (void)geometry; (void)update; (void)total;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetFileUsage(FMOD_SYSTEM *system, long long *sampleBytesRead, long long *streamBytesRead, long long *otherBytesRead)
{
    (void)system; (void)sampleBytesRead; (void)streamBytesRead; (void)otherBytesRead;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetSoundRAM(FMOD_SYSTEM *system, int *currentalloced, int *maxalloced, int *total)
{
    (void)system; (void)currentalloced; (void)maxalloced; (void)total;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_CreateSound(FMOD_SYSTEM *system, const char *name_or_data, FMOD_MODE mode, FMOD_CREATESOUNDEXINFO *exinfo, void **sound)
{
    (void)system; (void)name_or_data; (void)mode; (void)exinfo; (void)sound;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_CreateStream(FMOD_SYSTEM *system, const char *name_or_data, FMOD_MODE mode, FMOD_CREATESOUNDEXINFO *exinfo, void **sound)
{
    (void)system; (void)name_or_data; (void)mode; (void)exinfo; (void)sound;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_CreateDSP(FMOD_SYSTEM *system, FMOD_DSP_DESCRIPTION *description, void **dsp)
{
    (void)system; (void)description; (void)dsp;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_CreateDSPByType(FMOD_SYSTEM *system, FMOD_DSP_TYPE type, void **dsp)
{
    (void)system; (void)type; (void)dsp;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_CreateChannelGroup(FMOD_SYSTEM *system, const char *name, void **channelgroup)
{
    (void)system; (void)name; (void)channelgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_CreateSoundGroup(FMOD_SYSTEM *system, const char *name, void **soundgroup)
{
    (void)system; (void)name; (void)soundgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_CreateReverb3D(FMOD_SYSTEM *system, void **reverb)
{
    (void)system; (void)reverb;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_PlaySound(FMOD_SYSTEM *system, void *sound, void *channelGroup, FMOD_BOOL paused, void **channel)
{
    (void)system; (void)sound; (void)channelGroup; (void)paused; (void)channel;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_PlayDSP(FMOD_SYSTEM *system, void *dsp, void *channelGroup, FMOD_BOOL paused, void **channel)
{
    (void)system; (void)dsp; (void)channelGroup; (void)paused; (void)channel;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetChannel(FMOD_SYSTEM *system, int channelid, void **channel)
{
    (void)system; (void)channelid; (void)channel;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetMasterChannelGroup(FMOD_SYSTEM *system, void **channelgroup)
{
    (void)system; (void)channelgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetMasterSoundGroup(FMOD_SYSTEM *system, void **soundgroup)
{
    (void)system; (void)soundgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_AttachChannelGroupToPort(FMOD_SYSTEM *system, unsigned int portType, unsigned long long portIndex, void *channelgroup, FMOD_BOOL passThru)
{
    (void)system; (void)portType; (void)portIndex; (void)channelgroup; (void)passThru;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_DetachChannelGroupFromPort(FMOD_SYSTEM *system, void *channelgroup)
{
    (void)system; (void)channelgroup;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetReverbProperties(FMOD_SYSTEM *system, int instance, FMOD_REVERB_PROPERTIES *prop)
{
    (void)system; (void)instance; (void)prop;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetReverbProperties(FMOD_SYSTEM *system, int instance, FMOD_REVERB_PROPERTIES *prop)
{
    (void)system; (void)instance; (void)prop;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_LockDSP(FMOD_SYSTEM *system)
{
    (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_UnlockDSP(FMOD_SYSTEM *system)
{
    (void)system;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetRecordNumDrivers(FMOD_SYSTEM *system, int *numdrivers, int *numconnected)
{
    (void)system; (void)numdrivers; (void)numconnected;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetRecordDriverInfo(FMOD_SYSTEM *system, int id, void *name, int namelen, FMOD_GUID *guid, int *systemrate, FMOD_SPEAKERMODE *speakermode, int *speakermodechannels, FMOD_DRIVER_STATE *state)
{
    (void)system; (void)id; (void)name; (void)namelen; (void)guid; (void)systemrate; (void)speakermode; (void)speakermodechannels; (void)state;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetRecordPosition(FMOD_SYSTEM *system, int id, unsigned int *position)
{
    (void)system; (void)id; (void)position;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_RecordStart(FMOD_SYSTEM *system, int id, void *sound, FMOD_BOOL loop)
{
    (void)system; (void)id; (void)sound; (void)loop;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_RecordStop(FMOD_SYSTEM *system, int id)
{
    (void)system; (void)id;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_IsRecording(FMOD_SYSTEM *system, int id, FMOD_BOOL *recording)
{
    (void)system; (void)id; (void)recording;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_CreateGeometry(FMOD_SYSTEM *system, int maxpolygons, int maxvertices, void **geometry)
{
    (void)system; (void)maxpolygons; (void)maxvertices; (void)geometry;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetGeometrySettings(FMOD_SYSTEM *system, float maxworldsize)
{
    (void)system; (void)maxworldsize;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetGeometrySettings(FMOD_SYSTEM *system, float *maxworldsize)
{
    (void)system; (void)maxworldsize;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_LoadGeometry(FMOD_SYSTEM *system, void *data, int datasize, void **geometry)
{
    (void)system; (void)data; (void)datasize; (void)geometry;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetGeometryOcclusion(FMOD_SYSTEM *system, const FMOD_VECTOR *listener, const FMOD_VECTOR *source, float *direct, float *reverb)
{
    (void)system; (void)listener; (void)source; (void)direct; (void)reverb;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetNetworkProxy(FMOD_SYSTEM *system, const char *proxy)
{
    (void)system; (void)proxy;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetNetworkProxy(FMOD_SYSTEM *system, void *proxy, int proxylen)
{
    (void)system; (void)proxy; (void)proxylen;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetNetworkTimeout(FMOD_SYSTEM *system, int timeout)
{
    (void)system; (void)timeout;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetNetworkTimeout(FMOD_SYSTEM *system, int *timeout)
{
    (void)system; (void)timeout;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_SetUserData(FMOD_SYSTEM *system, void *userdata)
{
    (void)system; (void)userdata;
    return fv_core_unimpl();
}
FMOD_RESULT FMOD_System_GetUserData(FMOD_SYSTEM *system, void **userdata)
{
    (void)system; (void)userdata;
    return fv_core_unimpl();
}
