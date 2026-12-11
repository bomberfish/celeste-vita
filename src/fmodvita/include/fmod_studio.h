/* fmod_studio.h -- FMOD Studio C ABI as consumed by Celeste 1.4.0.0.
 * See docs/fmod-abi.md.  35 of these 169 entry points are reachable from the
 * game; the rest exist so a lazy Mono P/Invoke resolve cannot fail.
 *
 * NOT a drop-in replacement for FMOD's own fmod_studio.h.  Every out-handle
 * parameter here is `void **` where real FMOD declares a typed handle pointer
 * (`FMOD_STUDIO_BANK **` and so on).  That is deliberate and it is invisible to
 * the only consumer that matters -- Celeste's P/Invoke marshals all of these as
 * IntPtr, and a pointer is a pointer at the ABI level -- but it means a C
 * program written against FMOD's headers needs casts to compile against these.
 * If you are writing such a program, declare your handles as `void *`.
 */
#ifndef FMODVITA_FMOD_STUDIO_H
#define FMODVITA_FMOD_STUDIO_H

#include "fmod.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FMOD_STUDIO_SYSTEM            FMOD_STUDIO_SYSTEM;
typedef struct FMOD_STUDIO_EVENTDESCRIPTION  FMOD_STUDIO_EVENTDESCRIPTION;
typedef struct FMOD_STUDIO_EVENTINSTANCE     FMOD_STUDIO_EVENTINSTANCE;
typedef struct FMOD_STUDIO_PARAMETERINSTANCE FMOD_STUDIO_PARAMETERINSTANCE;
typedef struct FMOD_STUDIO_BUS               FMOD_STUDIO_BUS;
typedef struct FMOD_STUDIO_VCA               FMOD_STUDIO_VCA;
typedef struct FMOD_STUDIO_BANK              FMOD_STUDIO_BANK;
typedef struct FMOD_STUDIO_COMMANDREPLAY     FMOD_STUDIO_COMMANDREPLAY;

typedef FMOD_3D_ATTRIBUTES FMOD_STUDIO_3D_ATTRIBUTES;

typedef unsigned int FMOD_STUDIO_LOAD_BANK_FLAGS;
#define FMOD_STUDIO_LOAD_BANK_FLAGS_NORMAL                       ((FMOD_STUDIO_LOAD_BANK_FLAGS)0)
#define FMOD_STUDIO_LOAD_BANK_FLAGS_NONBLOCKING                  ((FMOD_STUDIO_LOAD_BANK_FLAGS)1)
#define FMOD_STUDIO_LOAD_BANK_FLAGS_DECOMPRESS_SAMPLES           ((FMOD_STUDIO_LOAD_BANK_FLAGS)2)

typedef unsigned int FMOD_STUDIO_INITFLAGS;
#define FMOD_STUDIO_INITFLAGS_NORMAL                             ((FMOD_STUDIO_INITFLAGS)0)
#define FMOD_STUDIO_INITFLAGS_LIVEUPDATE                         ((FMOD_STUDIO_INITFLAGS)1)
#define FMOD_STUDIO_INITFLAGS_ALLOW_MISSING_PLUGINS              ((FMOD_STUDIO_INITFLAGS)2)
#define FMOD_STUDIO_INITFLAGS_SYNCHRONOUS_UPDATE                 ((FMOD_STUDIO_INITFLAGS)4)
#define FMOD_STUDIO_INITFLAGS_DEFERRED_CALLBACKS                 ((FMOD_STUDIO_INITFLAGS)8)
#define FMOD_STUDIO_INITFLAGS_LOAD_FROM_UPDATE                   ((FMOD_STUDIO_INITFLAGS)16)

typedef int FMOD_STUDIO_PLAYBACK_STATE;
#define FMOD_STUDIO_PLAYBACK_STATE_PLAYING                       ((FMOD_STUDIO_PLAYBACK_STATE)0)
#define FMOD_STUDIO_PLAYBACK_STATE_SUSTAINING                    ((FMOD_STUDIO_PLAYBACK_STATE)1)
#define FMOD_STUDIO_PLAYBACK_STATE_STOPPED                       ((FMOD_STUDIO_PLAYBACK_STATE)2)
#define FMOD_STUDIO_PLAYBACK_STATE_STARTING                      ((FMOD_STUDIO_PLAYBACK_STATE)3)
#define FMOD_STUDIO_PLAYBACK_STATE_STOPPING                      ((FMOD_STUDIO_PLAYBACK_STATE)4)

typedef int FMOD_STUDIO_STOP_MODE;
#define FMOD_STUDIO_STOP_MODE_ALLOWFADEOUT                       ((FMOD_STUDIO_STOP_MODE)0)
#define FMOD_STUDIO_STOP_MODE_IMMEDIATE                          ((FMOD_STUDIO_STOP_MODE)1)

typedef int FMOD_STUDIO_LOADING_STATE;
#define FMOD_STUDIO_LOADING_STATE_UNLOADING                      ((FMOD_STUDIO_LOADING_STATE)0)
#define FMOD_STUDIO_LOADING_STATE_UNLOADED                       ((FMOD_STUDIO_LOADING_STATE)1)
#define FMOD_STUDIO_LOADING_STATE_LOADING                        ((FMOD_STUDIO_LOADING_STATE)2)
#define FMOD_STUDIO_LOADING_STATE_LOADED                         ((FMOD_STUDIO_LOADING_STATE)3)
#define FMOD_STUDIO_LOADING_STATE_ERROR                          ((FMOD_STUDIO_LOADING_STATE)4)

typedef int FMOD_STUDIO_EVENT_PROPERTY;
#define FMOD_STUDIO_EVENT_PROPERTY_CHANNELPRIORITY               ((FMOD_STUDIO_EVENT_PROPERTY)0)
#define FMOD_STUDIO_EVENT_PROPERTY_SCHEDULE_DELAY                ((FMOD_STUDIO_EVENT_PROPERTY)1)
#define FMOD_STUDIO_EVENT_PROPERTY_SCHEDULE_LOOKAHEAD            ((FMOD_STUDIO_EVENT_PROPERTY)2)
#define FMOD_STUDIO_EVENT_PROPERTY_MINIMUM_DISTANCE              ((FMOD_STUDIO_EVENT_PROPERTY)3)
#define FMOD_STUDIO_EVENT_PROPERTY_MAXIMUM_DISTANCE              ((FMOD_STUDIO_EVENT_PROPERTY)4)

typedef int FMOD_STUDIO_PARAMETER_TYPE;
#define FMOD_STUDIO_PARAMETER_TYPE_GAME_CONTROLLED               ((FMOD_STUDIO_PARAMETER_TYPE)0)
#define FMOD_STUDIO_PARAMETER_TYPE_AUTOMATIC_DISTANCE            ((FMOD_STUDIO_PARAMETER_TYPE)1)
#define FMOD_STUDIO_PARAMETER_TYPE_AUTOMATIC_EVENT_CONE_ANGLE    ((FMOD_STUDIO_PARAMETER_TYPE)2)
#define FMOD_STUDIO_PARAMETER_TYPE_AUTOMATIC_EVENT_ORIENTATION   ((FMOD_STUDIO_PARAMETER_TYPE)3)
#define FMOD_STUDIO_PARAMETER_TYPE_AUTOMATIC_DIRECTION           ((FMOD_STUDIO_PARAMETER_TYPE)4)
#define FMOD_STUDIO_PARAMETER_TYPE_AUTOMATIC_ELEVATION           ((FMOD_STUDIO_PARAMETER_TYPE)5)
#define FMOD_STUDIO_PARAMETER_TYPE_AUTOMATIC_LISTENER_ORIENTATION ((FMOD_STUDIO_PARAMETER_TYPE)6)

typedef int FMOD_STUDIO_USER_PROPERTY_TYPE;
#define FMOD_STUDIO_USER_PROPERTY_TYPE_INTEGER                   ((FMOD_STUDIO_USER_PROPERTY_TYPE)0)
#define FMOD_STUDIO_USER_PROPERTY_TYPE_BOOLEAN                   ((FMOD_STUDIO_USER_PROPERTY_TYPE)1)
#define FMOD_STUDIO_USER_PROPERTY_TYPE_FLOAT                     ((FMOD_STUDIO_USER_PROPERTY_TYPE)2)
#define FMOD_STUDIO_USER_PROPERTY_TYPE_STRING                    ((FMOD_STUDIO_USER_PROPERTY_TYPE)3)

typedef int FMOD_STUDIO_INSTANCETYPE;
#define FMOD_STUDIO_INSTANCETYPE_NONE                            ((FMOD_STUDIO_INSTANCETYPE)0)
#define FMOD_STUDIO_INSTANCETYPE_SYSTEM                          ((FMOD_STUDIO_INSTANCETYPE)1)
#define FMOD_STUDIO_INSTANCETYPE_EVENTDESCRIPTION                ((FMOD_STUDIO_INSTANCETYPE)2)
#define FMOD_STUDIO_INSTANCETYPE_EVENTINSTANCE                   ((FMOD_STUDIO_INSTANCETYPE)3)
#define FMOD_STUDIO_INSTANCETYPE_PARAMETERINSTANCE               ((FMOD_STUDIO_INSTANCETYPE)4)
#define FMOD_STUDIO_INSTANCETYPE_BUS                             ((FMOD_STUDIO_INSTANCETYPE)5)
#define FMOD_STUDIO_INSTANCETYPE_VCA                             ((FMOD_STUDIO_INSTANCETYPE)6)
#define FMOD_STUDIO_INSTANCETYPE_BANK                            ((FMOD_STUDIO_INSTANCETYPE)7)
#define FMOD_STUDIO_INSTANCETYPE_COMMANDREPLAY                   ((FMOD_STUDIO_INSTANCETYPE)8)

typedef unsigned int FMOD_STUDIO_EVENT_CALLBACK_TYPE;
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_CREATED                  ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)1)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_DESTROYED                ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)2)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_STARTING                 ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)4)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_STARTED                  ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)8)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_RESTARTED                ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)16)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_STOPPED                  ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)32)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_START_FAILED             ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)64)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_CREATE_PROGRAMMER_SOUND  ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)128)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_DESTROY_PROGRAMMER_SOUND ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)256)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_PLUGIN_CREATED           ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)512)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_PLUGIN_DESTROYED         ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)1024)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_TIMELINE_MARKER          ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)2048)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_TIMELINE_BEAT            ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)4096)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_SOUND_PLAYED             ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)8192)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_SOUND_STOPPED            ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)16384)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_REAL_TO_VIRTUAL          ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)32768)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_VIRTUAL_TO_REAL          ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)0x10000)
#define FMOD_STUDIO_EVENT_CALLBACK_TYPE_ALL                      ((FMOD_STUDIO_EVENT_CALLBACK_TYPE)0xffffffff)

typedef unsigned int FMOD_STUDIO_SYSTEM_CALLBACK_TYPE;
#define FMOD_STUDIO_SYSTEM_CALLBACK_TYPE_PREUPDATE               ((FMOD_STUDIO_SYSTEM_CALLBACK_TYPE)1)
#define FMOD_STUDIO_SYSTEM_CALLBACK_TYPE_POSTUPDATE              ((FMOD_STUDIO_SYSTEM_CALLBACK_TYPE)2)
#define FMOD_STUDIO_SYSTEM_CALLBACK_TYPE_BANK_UNLOAD             ((FMOD_STUDIO_SYSTEM_CALLBACK_TYPE)4)
#define FMOD_STUDIO_SYSTEM_CALLBACK_TYPE_ALL                     ((FMOD_STUDIO_SYSTEM_CALLBACK_TYPE)0xffffffff)

typedef int FMOD_STUDIO_LOAD_MEMORY_MODE;
#define FMOD_STUDIO_LOAD_MEMORY_MODE_LOAD_MEMORY                 ((FMOD_STUDIO_LOAD_MEMORY_MODE)0)
#define FMOD_STUDIO_LOAD_MEMORY_MODE_LOAD_MEMORY_POINT           ((FMOD_STUDIO_LOAD_MEMORY_MODE)1)

typedef unsigned int FMOD_STUDIO_COMMANDCAPTURE_FLAGS;
#define FMOD_STUDIO_COMMANDCAPTURE_FLAGS_NORMAL                  ((FMOD_STUDIO_COMMANDCAPTURE_FLAGS)0)
#define FMOD_STUDIO_COMMANDCAPTURE_FLAGS_FILEFLUSH               ((FMOD_STUDIO_COMMANDCAPTURE_FLAGS)1)
#define FMOD_STUDIO_COMMANDCAPTURE_FLAGS_SKIP_INITIAL_STATE      ((FMOD_STUDIO_COMMANDCAPTURE_FLAGS)2)

typedef unsigned int FMOD_STUDIO_COMMANDREPLAY_FLAGS;
#define FMOD_STUDIO_COMMANDREPLAY_FLAGS_NORMAL                   ((FMOD_STUDIO_COMMANDREPLAY_FLAGS)0)
#define FMOD_STUDIO_COMMANDREPLAY_FLAGS_SKIP_CLEANUP             ((FMOD_STUDIO_COMMANDREPLAY_FLAGS)1)
#define FMOD_STUDIO_COMMANDREPLAY_FLAGS_FAST_FORWARD             ((FMOD_STUDIO_COMMANDREPLAY_FLAGS)2)
#define FMOD_STUDIO_COMMANDREPLAY_FLAGS_SKIP_BANK_LOAD           ((FMOD_STUDIO_COMMANDREPLAY_FLAGS)4)


typedef FMOD_RESULT (*FMOD_STUDIO_EVENT_CALLBACK)(FMOD_STUDIO_EVENT_CALLBACK_TYPE type, FMOD_STUDIO_EVENTINSTANCE *event, void *parameters);
typedef FMOD_RESULT (*FMOD_STUDIO_SYSTEM_CALLBACK)(FMOD_STUDIO_SYSTEM *system, FMOD_STUDIO_SYSTEM_CALLBACK_TYPE type, void *commanddata, void *userdata);
typedef FMOD_RESULT (*FMOD_STUDIO_COMMANDREPLAY_FRAME_CALLBACK)(FMOD_STUDIO_COMMANDREPLAY *replay, int commandindex, float currenttime, void *userdata);
typedef FMOD_RESULT (*FMOD_STUDIO_COMMANDREPLAY_LOAD_BANK_CALLBACK)(FMOD_STUDIO_COMMANDREPLAY *replay, int commandindex, FMOD_GUID bankguid, const char *bankfilename, FMOD_STUDIO_LOAD_BANK_FLAGS flags, FMOD_STUDIO_BANK **bank, void *userdata);
typedef FMOD_RESULT (*FMOD_STUDIO_COMMANDREPLAY_CREATE_INSTANCE_CALLBACK)(FMOD_STUDIO_COMMANDREPLAY *replay, int commandindex, FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, FMOD_STUDIO_EVENTINSTANCE **instance, void *userdata);

#define FMOD_STUDIO_LOAD_MEMORY_ALIGNMENT 32

typedef struct FMOD_STUDIO_ADVANCEDSETTINGS {
    int cbsize, commandqueuesize, handleinitialsize, studioupdateperiod;
    int idlesampledatapoolsize, streamingscheduledelay;
} FMOD_STUDIO_ADVANCEDSETTINGS;   /* Marshal.SizeOf == 24 */

typedef struct FMOD_STUDIO_BANK_INFO {
    int size; void *userdata; int userdatalength;
    FMOD_FILE_OPENCALLBACK opencallback; FMOD_FILE_CLOSECALLBACK closecallback;
    FMOD_FILE_READCALLBACK readcallback; FMOD_FILE_SEEKCALLBACK seekcallback;
} FMOD_STUDIO_BANK_INFO;          /* Marshal.SizeOf == 28 */

typedef struct FMOD_STUDIO_CPU_USAGE {
    float dspusage, streamusage, geometryusage, updateusage, studiousage;
} FMOD_STUDIO_CPU_USAGE;

typedef struct FMOD_STUDIO_BUFFER_INFO {
    int currentusage, peakusage, capacity, stallcount; float stalltime;
} FMOD_STUDIO_BUFFER_INFO;

typedef struct FMOD_STUDIO_BUFFER_USAGE {
    FMOD_STUDIO_BUFFER_INFO studiocommandqueue, studiohandle;
} FMOD_STUDIO_BUFFER_USAGE;

typedef struct FMOD_STUDIO_PARAMETER_DESCRIPTION {
    const char *name; int index; float minimum, maximum, defaultvalue;
    FMOD_STUDIO_PARAMETER_TYPE type;
} FMOD_STUDIO_PARAMETER_DESCRIPTION;

typedef struct FMOD_STUDIO_USER_PROPERTY {
    const char *name; FMOD_STUDIO_USER_PROPERTY_TYPE type;
    union { int intvalue; FMOD_BOOL boolvalue; float floatvalue; const char *stringvalue; };
} FMOD_STUDIO_USER_PROPERTY;

typedef struct FMOD_STUDIO_SOUND_INFO {
    void *name_or_data; FMOD_MODE mode; FMOD_CREATESOUNDEXINFO exinfo;
    int subsoundindex;
} FMOD_STUDIO_SOUND_INFO;

typedef struct FMOD_STUDIO_TIMELINE_MARKER_PROPERTIES {
    const char *name; int position;
} FMOD_STUDIO_TIMELINE_MARKER_PROPERTIES;

typedef struct FMOD_STUDIO_TIMELINE_BEAT_PROPERTIES {
    int bar, beat, position; float tempo; int timesignatureupper, timesignaturelower;
} FMOD_STUDIO_TIMELINE_BEAT_PROPERTIES;

typedef struct FMOD_STUDIO_PLUGIN_INSTANCE_PROPERTIES {
    const char *name; FMOD_DSP *dsp;
} FMOD_STUDIO_PLUGIN_INSTANCE_PROPERTIES;

typedef struct FMOD_STUDIO_PROGRAMMER_SOUND_PROPERTIES {
    const char *name; FMOD_SOUND *sound; int subsoundIndex;
} FMOD_STUDIO_PROGRAMMER_SOUND_PROPERTIES;

typedef struct FMOD_STUDIO_COMMAND_INFO {
    const char *commandname; int parentcommandindex, framenumber; float frametime;
    FMOD_STUDIO_INSTANCETYPE instancetype, outputtype;
    unsigned int instancehandle, outputhandle;
} FMOD_STUDIO_COMMAND_INFO;

/* ---- entry points ------------------------------------------------------ */
FMOD_BOOL FMOD_Studio_Bank_IsValid(FMOD_STUDIO_BANK *bank);
FMOD_RESULT FMOD_Studio_Bank_GetID(FMOD_STUDIO_BANK *bank, FMOD_GUID *id);
FMOD_RESULT FMOD_Studio_Bank_GetPath(FMOD_STUDIO_BANK *bank, char *path, int size, int *retrieved);
FMOD_RESULT FMOD_Studio_Bank_Unload(FMOD_STUDIO_BANK *bank);
FMOD_RESULT FMOD_Studio_Bank_LoadSampleData(FMOD_STUDIO_BANK *bank);
FMOD_RESULT FMOD_Studio_Bank_UnloadSampleData(FMOD_STUDIO_BANK *bank);
FMOD_RESULT FMOD_Studio_Bank_GetLoadingState(FMOD_STUDIO_BANK *bank, FMOD_STUDIO_LOADING_STATE *state);
FMOD_RESULT FMOD_Studio_Bank_GetSampleLoadingState(FMOD_STUDIO_BANK *bank, FMOD_STUDIO_LOADING_STATE *state);
FMOD_RESULT FMOD_Studio_Bank_GetStringCount(FMOD_STUDIO_BANK *bank, int *count);
FMOD_RESULT FMOD_Studio_Bank_GetStringInfo(FMOD_STUDIO_BANK *bank, int index, FMOD_GUID *id, char *path, int size, int *retrieved);
FMOD_RESULT FMOD_Studio_Bank_GetEventCount(FMOD_STUDIO_BANK *bank, int *count);
FMOD_RESULT FMOD_Studio_Bank_GetEventList(FMOD_STUDIO_BANK *bank, void **array, int capacity, int *count);
FMOD_RESULT FMOD_Studio_Bank_GetBusCount(FMOD_STUDIO_BANK *bank, int *count);
FMOD_RESULT FMOD_Studio_Bank_GetBusList(FMOD_STUDIO_BANK *bank, void **array, int capacity, int *count);
FMOD_RESULT FMOD_Studio_Bank_GetVCACount(FMOD_STUDIO_BANK *bank, int *count);
FMOD_RESULT FMOD_Studio_Bank_GetVCAList(FMOD_STUDIO_BANK *bank, void **array, int capacity, int *count);
FMOD_RESULT FMOD_Studio_Bank_GetUserData(FMOD_STUDIO_BANK *studiosystem, void **userdata);
FMOD_RESULT FMOD_Studio_Bank_SetUserData(FMOD_STUDIO_BANK *studiosystem, void *userdata);
FMOD_BOOL FMOD_Studio_Bus_IsValid(FMOD_STUDIO_BUS *bus);
FMOD_RESULT FMOD_Studio_Bus_GetID(FMOD_STUDIO_BUS *bus, FMOD_GUID *id);
FMOD_RESULT FMOD_Studio_Bus_GetPath(FMOD_STUDIO_BUS *bus, char *path, int size, int *retrieved);
FMOD_RESULT FMOD_Studio_Bus_GetVolume(FMOD_STUDIO_BUS *bus, float *volume, float *finalvolume);
FMOD_RESULT FMOD_Studio_Bus_SetVolume(FMOD_STUDIO_BUS *bus, float volume);
FMOD_RESULT FMOD_Studio_Bus_GetPaused(FMOD_STUDIO_BUS *bus, FMOD_BOOL *paused);
FMOD_RESULT FMOD_Studio_Bus_SetPaused(FMOD_STUDIO_BUS *bus, FMOD_BOOL paused);
FMOD_RESULT FMOD_Studio_Bus_GetMute(FMOD_STUDIO_BUS *bus, FMOD_BOOL *mute);
FMOD_RESULT FMOD_Studio_Bus_SetMute(FMOD_STUDIO_BUS *bus, FMOD_BOOL mute);
FMOD_RESULT FMOD_Studio_Bus_StopAllEvents(FMOD_STUDIO_BUS *bus, FMOD_STUDIO_STOP_MODE mode);
FMOD_RESULT FMOD_Studio_Bus_LockChannelGroup(FMOD_STUDIO_BUS *bus);
FMOD_RESULT FMOD_Studio_Bus_UnlockChannelGroup(FMOD_STUDIO_BUS *bus);
FMOD_RESULT FMOD_Studio_Bus_GetChannelGroup(FMOD_STUDIO_BUS *bus, void **group);
FMOD_BOOL FMOD_Studio_CommandReplay_IsValid(FMOD_STUDIO_COMMANDREPLAY *replay);
FMOD_RESULT FMOD_Studio_CommandReplay_GetSystem(FMOD_STUDIO_COMMANDREPLAY *replay, void **system);
FMOD_RESULT FMOD_Studio_CommandReplay_GetLength(FMOD_STUDIO_COMMANDREPLAY *replay, float *totalTime);
FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandCount(FMOD_STUDIO_COMMANDREPLAY *replay, int *count);
FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandInfo(FMOD_STUDIO_COMMANDREPLAY *replay, int commandIndex, FMOD_STUDIO_COMMAND_INFO *info);
FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandString(FMOD_STUDIO_COMMANDREPLAY *replay, int commandIndex, char *description, int capacity);
FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandAtTime(FMOD_STUDIO_COMMANDREPLAY *replay, float time, int *commandIndex);
FMOD_RESULT FMOD_Studio_CommandReplay_SetBankPath(FMOD_STUDIO_COMMANDREPLAY *replay, const char *bankPath);
FMOD_RESULT FMOD_Studio_CommandReplay_Start(FMOD_STUDIO_COMMANDREPLAY *replay);
FMOD_RESULT FMOD_Studio_CommandReplay_Stop(FMOD_STUDIO_COMMANDREPLAY *replay);
FMOD_RESULT FMOD_Studio_CommandReplay_SeekToTime(FMOD_STUDIO_COMMANDREPLAY *replay, float time);
FMOD_RESULT FMOD_Studio_CommandReplay_SeekToCommand(FMOD_STUDIO_COMMANDREPLAY *replay, int commandIndex);
FMOD_RESULT FMOD_Studio_CommandReplay_GetPaused(FMOD_STUDIO_COMMANDREPLAY *replay, FMOD_BOOL *paused);
FMOD_RESULT FMOD_Studio_CommandReplay_SetPaused(FMOD_STUDIO_COMMANDREPLAY *replay, FMOD_BOOL paused);
FMOD_RESULT FMOD_Studio_CommandReplay_GetPlaybackState(FMOD_STUDIO_COMMANDREPLAY *replay, FMOD_STUDIO_PLAYBACK_STATE *state);
FMOD_RESULT FMOD_Studio_CommandReplay_GetCurrentCommand(FMOD_STUDIO_COMMANDREPLAY *replay, int *commandIndex, float *currentTime);
FMOD_RESULT FMOD_Studio_CommandReplay_Release(FMOD_STUDIO_COMMANDREPLAY *replay);
FMOD_RESULT FMOD_Studio_CommandReplay_SetFrameCallback(FMOD_STUDIO_COMMANDREPLAY *replay, FMOD_STUDIO_COMMANDREPLAY_FRAME_CALLBACK callback);
FMOD_RESULT FMOD_Studio_CommandReplay_SetLoadBankCallback(FMOD_STUDIO_COMMANDREPLAY *replay, FMOD_STUDIO_COMMANDREPLAY_LOAD_BANK_CALLBACK callback);
FMOD_RESULT FMOD_Studio_CommandReplay_SetCreateInstanceCallback(FMOD_STUDIO_COMMANDREPLAY *replay, FMOD_STUDIO_COMMANDREPLAY_CREATE_INSTANCE_CALLBACK callback);
FMOD_RESULT FMOD_Studio_CommandReplay_GetUserData(FMOD_STUDIO_COMMANDREPLAY *replay, void **userdata);
FMOD_RESULT FMOD_Studio_CommandReplay_SetUserData(FMOD_STUDIO_COMMANDREPLAY *replay, void *userdata);
FMOD_BOOL FMOD_Studio_EventDescription_IsValid(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription);
FMOD_RESULT FMOD_Studio_EventDescription_GetID(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, FMOD_GUID *id);
FMOD_RESULT FMOD_Studio_EventDescription_GetPath(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, char *path, int size, int *retrieved);
FMOD_RESULT FMOD_Studio_EventDescription_GetParameterCount(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, int *count);
FMOD_RESULT FMOD_Studio_EventDescription_GetParameterByIndex(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, int index, FMOD_STUDIO_PARAMETER_DESCRIPTION *parameter);
FMOD_RESULT FMOD_Studio_EventDescription_GetParameter(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, const char *name, FMOD_STUDIO_PARAMETER_DESCRIPTION *parameter);
FMOD_RESULT FMOD_Studio_EventDescription_GetUserPropertyCount(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, int *count);
FMOD_RESULT FMOD_Studio_EventDescription_GetUserPropertyByIndex(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, int index, FMOD_STUDIO_USER_PROPERTY *property);
FMOD_RESULT FMOD_Studio_EventDescription_GetUserProperty(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, const char *name, FMOD_STUDIO_USER_PROPERTY *property);
FMOD_RESULT FMOD_Studio_EventDescription_GetLength(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, int *length);
FMOD_RESULT FMOD_Studio_EventDescription_GetMinimumDistance(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, float *distance);
FMOD_RESULT FMOD_Studio_EventDescription_GetMaximumDistance(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, float *distance);
FMOD_RESULT FMOD_Studio_EventDescription_GetSoundSize(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, float *size);
FMOD_RESULT FMOD_Studio_EventDescription_IsSnapshot(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, FMOD_BOOL *snapshot);
FMOD_RESULT FMOD_Studio_EventDescription_IsOneshot(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, FMOD_BOOL *oneshot);
FMOD_RESULT FMOD_Studio_EventDescription_IsStream(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, FMOD_BOOL *isStream);
FMOD_RESULT FMOD_Studio_EventDescription_Is3D(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, FMOD_BOOL *is3D);
FMOD_RESULT FMOD_Studio_EventDescription_HasCue(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, FMOD_BOOL *cue);
FMOD_RESULT FMOD_Studio_EventDescription_CreateInstance(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, void **instance);
FMOD_RESULT FMOD_Studio_EventDescription_GetInstanceCount(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, int *count);
FMOD_RESULT FMOD_Studio_EventDescription_GetInstanceList(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, void **array, int capacity, int *count);
FMOD_RESULT FMOD_Studio_EventDescription_LoadSampleData(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription);
FMOD_RESULT FMOD_Studio_EventDescription_UnloadSampleData(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription);
FMOD_RESULT FMOD_Studio_EventDescription_GetSampleLoadingState(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, FMOD_STUDIO_LOADING_STATE *state);
FMOD_RESULT FMOD_Studio_EventDescription_ReleaseAllInstances(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription);
FMOD_RESULT FMOD_Studio_EventDescription_SetCallback(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, FMOD_STUDIO_EVENT_CALLBACK callback, FMOD_STUDIO_EVENT_CALLBACK_TYPE callbackmask);
FMOD_RESULT FMOD_Studio_EventDescription_GetUserData(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, void **userdata);
FMOD_RESULT FMOD_Studio_EventDescription_SetUserData(FMOD_STUDIO_EVENTDESCRIPTION *eventdescription, void *userdata);
FMOD_BOOL FMOD_Studio_EventInstance_IsValid(FMOD_STUDIO_EVENTINSTANCE *_event);
FMOD_RESULT FMOD_Studio_EventInstance_GetDescription(FMOD_STUDIO_EVENTINSTANCE *_event, void **description);
FMOD_RESULT FMOD_Studio_EventInstance_GetVolume(FMOD_STUDIO_EVENTINSTANCE *_event, float *volume, float *finalvolume);
FMOD_RESULT FMOD_Studio_EventInstance_SetVolume(FMOD_STUDIO_EVENTINSTANCE *_event, float volume);
FMOD_RESULT FMOD_Studio_EventInstance_GetPitch(FMOD_STUDIO_EVENTINSTANCE *_event, float *pitch, float *finalpitch);
FMOD_RESULT FMOD_Studio_EventInstance_SetPitch(FMOD_STUDIO_EVENTINSTANCE *_event, float pitch);
FMOD_RESULT FMOD_Studio_EventInstance_Get3DAttributes(FMOD_STUDIO_EVENTINSTANCE *_event, FMOD_STUDIO_3D_ATTRIBUTES *attributes);
FMOD_RESULT FMOD_Studio_EventInstance_Set3DAttributes(FMOD_STUDIO_EVENTINSTANCE *_event, FMOD_STUDIO_3D_ATTRIBUTES *attributes);
FMOD_RESULT FMOD_Studio_EventInstance_GetListenerMask(FMOD_STUDIO_EVENTINSTANCE *_event, unsigned int *mask);
FMOD_RESULT FMOD_Studio_EventInstance_SetListenerMask(FMOD_STUDIO_EVENTINSTANCE *_event, unsigned int mask);
FMOD_RESULT FMOD_Studio_EventInstance_GetProperty(FMOD_STUDIO_EVENTINSTANCE *_event, FMOD_STUDIO_EVENT_PROPERTY index, float *value);
FMOD_RESULT FMOD_Studio_EventInstance_SetProperty(FMOD_STUDIO_EVENTINSTANCE *_event, FMOD_STUDIO_EVENT_PROPERTY index, float value);
FMOD_RESULT FMOD_Studio_EventInstance_GetReverbLevel(FMOD_STUDIO_EVENTINSTANCE *_event, int index, float *level);
FMOD_RESULT FMOD_Studio_EventInstance_SetReverbLevel(FMOD_STUDIO_EVENTINSTANCE *_event, int index, float level);
FMOD_RESULT FMOD_Studio_EventInstance_GetPaused(FMOD_STUDIO_EVENTINSTANCE *_event, FMOD_BOOL *paused);
FMOD_RESULT FMOD_Studio_EventInstance_SetPaused(FMOD_STUDIO_EVENTINSTANCE *_event, FMOD_BOOL paused);
FMOD_RESULT FMOD_Studio_EventInstance_Start(FMOD_STUDIO_EVENTINSTANCE *_event);
FMOD_RESULT FMOD_Studio_EventInstance_Stop(FMOD_STUDIO_EVENTINSTANCE *_event, FMOD_STUDIO_STOP_MODE mode);
FMOD_RESULT FMOD_Studio_EventInstance_GetTimelinePosition(FMOD_STUDIO_EVENTINSTANCE *_event, int *position);
FMOD_RESULT FMOD_Studio_EventInstance_SetTimelinePosition(FMOD_STUDIO_EVENTINSTANCE *_event, int position);
FMOD_RESULT FMOD_Studio_EventInstance_GetPlaybackState(FMOD_STUDIO_EVENTINSTANCE *_event, FMOD_STUDIO_PLAYBACK_STATE *state);
FMOD_RESULT FMOD_Studio_EventInstance_GetChannelGroup(FMOD_STUDIO_EVENTINSTANCE *_event, void **group);
FMOD_RESULT FMOD_Studio_EventInstance_Release(FMOD_STUDIO_EVENTINSTANCE *_event);
FMOD_RESULT FMOD_Studio_EventInstance_IsVirtual(FMOD_STUDIO_EVENTINSTANCE *_event, FMOD_BOOL *virtualstate);
FMOD_RESULT FMOD_Studio_EventInstance_GetParameter(FMOD_STUDIO_EVENTINSTANCE *_event, const char *name, void **parameter);
FMOD_RESULT FMOD_Studio_EventInstance_GetParameterByIndex(FMOD_STUDIO_EVENTINSTANCE *_event, int index, void **parameter);
FMOD_RESULT FMOD_Studio_EventInstance_GetParameterCount(FMOD_STUDIO_EVENTINSTANCE *_event, int *count);
FMOD_RESULT FMOD_Studio_EventInstance_GetParameterValue(FMOD_STUDIO_EVENTINSTANCE *_event, const char *name, float *value, float *finalvalue);
FMOD_RESULT FMOD_Studio_EventInstance_SetParameterValue(FMOD_STUDIO_EVENTINSTANCE *_event, const char *name, float value);
FMOD_RESULT FMOD_Studio_EventInstance_GetParameterValueByIndex(FMOD_STUDIO_EVENTINSTANCE *_event, int index, float *value, float *finalvalue);
FMOD_RESULT FMOD_Studio_EventInstance_SetParameterValueByIndex(FMOD_STUDIO_EVENTINSTANCE *_event, int index, float value);
FMOD_RESULT FMOD_Studio_EventInstance_SetParameterValuesByIndices(FMOD_STUDIO_EVENTINSTANCE *_event, int *indices, float *values, int count);
FMOD_RESULT FMOD_Studio_EventInstance_TriggerCue(FMOD_STUDIO_EVENTINSTANCE *_event);
FMOD_RESULT FMOD_Studio_EventInstance_SetCallback(FMOD_STUDIO_EVENTINSTANCE *_event, FMOD_STUDIO_EVENT_CALLBACK callback, FMOD_STUDIO_EVENT_CALLBACK_TYPE callbackmask);
FMOD_RESULT FMOD_Studio_EventInstance_GetUserData(FMOD_STUDIO_EVENTINSTANCE *_event, void **userdata);
FMOD_RESULT FMOD_Studio_EventInstance_SetUserData(FMOD_STUDIO_EVENTINSTANCE *_event, void *userdata);
FMOD_BOOL FMOD_Studio_ParameterInstance_IsValid(FMOD_STUDIO_PARAMETERINSTANCE *parameter);
FMOD_RESULT FMOD_Studio_ParameterInstance_GetDescription(FMOD_STUDIO_PARAMETERINSTANCE *parameter, FMOD_STUDIO_PARAMETER_DESCRIPTION *description);
FMOD_RESULT FMOD_Studio_ParameterInstance_GetValue(FMOD_STUDIO_PARAMETERINSTANCE *parameter, float *value);
FMOD_RESULT FMOD_Studio_ParameterInstance_SetValue(FMOD_STUDIO_PARAMETERINSTANCE *parameter, float value);
FMOD_RESULT FMOD_Studio_System_Create(void **studiosystem, unsigned int headerversion);
FMOD_BOOL FMOD_Studio_System_IsValid(FMOD_STUDIO_SYSTEM *studiosystem);
FMOD_RESULT FMOD_Studio_System_SetAdvancedSettings(FMOD_STUDIO_SYSTEM *studiosystem, FMOD_STUDIO_ADVANCEDSETTINGS *settings);
FMOD_RESULT FMOD_Studio_System_GetAdvancedSettings(FMOD_STUDIO_SYSTEM *studiosystem, FMOD_STUDIO_ADVANCEDSETTINGS *settings);
FMOD_RESULT FMOD_Studio_System_Initialize(FMOD_STUDIO_SYSTEM *studiosystem, int maxchannels, FMOD_STUDIO_INITFLAGS studioFlags, FMOD_INITFLAGS flags, void *extradriverdata);
FMOD_RESULT FMOD_Studio_System_Release(FMOD_STUDIO_SYSTEM *studiosystem);
FMOD_RESULT FMOD_Studio_System_Update(FMOD_STUDIO_SYSTEM *studiosystem);
FMOD_RESULT FMOD_Studio_System_GetLowLevelSystem(FMOD_STUDIO_SYSTEM *studiosystem, void **system);
FMOD_RESULT FMOD_Studio_System_GetEvent(FMOD_STUDIO_SYSTEM *studiosystem, const char *path, void **description);
FMOD_RESULT FMOD_Studio_System_GetBus(FMOD_STUDIO_SYSTEM *studiosystem, const char *path, void **bus);
FMOD_RESULT FMOD_Studio_System_GetVCA(FMOD_STUDIO_SYSTEM *studiosystem, const char *path, void **vca);
FMOD_RESULT FMOD_Studio_System_GetBank(FMOD_STUDIO_SYSTEM *studiosystem, const char *path, void **bank);
FMOD_RESULT FMOD_Studio_System_GetEventByID(FMOD_STUDIO_SYSTEM *studiosystem, FMOD_GUID *guid, void **description);
FMOD_RESULT FMOD_Studio_System_GetBusByID(FMOD_STUDIO_SYSTEM *studiosystem, FMOD_GUID *guid, void **bus);
FMOD_RESULT FMOD_Studio_System_GetVCAByID(FMOD_STUDIO_SYSTEM *studiosystem, FMOD_GUID *guid, void **vca);
FMOD_RESULT FMOD_Studio_System_GetBankByID(FMOD_STUDIO_SYSTEM *studiosystem, FMOD_GUID *guid, void **bank);
FMOD_RESULT FMOD_Studio_System_GetSoundInfo(FMOD_STUDIO_SYSTEM *studiosystem, const char *key, FMOD_STUDIO_SOUND_INFO *info);
FMOD_RESULT FMOD_Studio_System_LookupID(FMOD_STUDIO_SYSTEM *studiosystem, const char *path, FMOD_GUID *guid);
FMOD_RESULT FMOD_Studio_System_LookupPath(FMOD_STUDIO_SYSTEM *studiosystem, FMOD_GUID *guid, char *path, int size, int *retrieved);
FMOD_RESULT FMOD_Studio_System_GetNumListeners(FMOD_STUDIO_SYSTEM *studiosystem, int *numlisteners);
FMOD_RESULT FMOD_Studio_System_SetNumListeners(FMOD_STUDIO_SYSTEM *studiosystem, int numlisteners);
FMOD_RESULT FMOD_Studio_System_GetListenerAttributes(FMOD_STUDIO_SYSTEM *studiosystem, int listener, FMOD_STUDIO_3D_ATTRIBUTES *attributes);
FMOD_RESULT FMOD_Studio_System_SetListenerAttributes(FMOD_STUDIO_SYSTEM *studiosystem, int listener, FMOD_STUDIO_3D_ATTRIBUTES *attributes);
FMOD_RESULT FMOD_Studio_System_GetListenerWeight(FMOD_STUDIO_SYSTEM *studiosystem, int listener, float *weight);
FMOD_RESULT FMOD_Studio_System_SetListenerWeight(FMOD_STUDIO_SYSTEM *studiosystem, int listener, float weight);
FMOD_RESULT FMOD_Studio_System_LoadBankFile(FMOD_STUDIO_SYSTEM *studiosystem, const char *filename, FMOD_STUDIO_LOAD_BANK_FLAGS flags, void **bank);
FMOD_RESULT FMOD_Studio_System_LoadBankMemory(FMOD_STUDIO_SYSTEM *studiosystem, const char *buffer, int length, FMOD_STUDIO_LOAD_MEMORY_MODE mode, FMOD_STUDIO_LOAD_BANK_FLAGS flags, void **bank);
FMOD_RESULT FMOD_Studio_System_LoadBankCustom(FMOD_STUDIO_SYSTEM *studiosystem, FMOD_STUDIO_BANK_INFO *info, FMOD_STUDIO_LOAD_BANK_FLAGS flags, void **bank);
FMOD_RESULT FMOD_Studio_System_UnloadAll(FMOD_STUDIO_SYSTEM *studiosystem);
FMOD_RESULT FMOD_Studio_System_FlushCommands(FMOD_STUDIO_SYSTEM *studiosystem);
FMOD_RESULT FMOD_Studio_System_FlushSampleLoading(FMOD_STUDIO_SYSTEM *studiosystem);
FMOD_RESULT FMOD_Studio_System_StartCommandCapture(FMOD_STUDIO_SYSTEM *studiosystem, const char *path, FMOD_STUDIO_COMMANDCAPTURE_FLAGS flags);
FMOD_RESULT FMOD_Studio_System_StopCommandCapture(FMOD_STUDIO_SYSTEM *studiosystem);
FMOD_RESULT FMOD_Studio_System_LoadCommandReplay(FMOD_STUDIO_SYSTEM *studiosystem, const char *path, FMOD_STUDIO_COMMANDREPLAY_FLAGS flags, void **commandReplay);
FMOD_RESULT FMOD_Studio_System_GetBankCount(FMOD_STUDIO_SYSTEM *studiosystem, int *count);
FMOD_RESULT FMOD_Studio_System_GetBankList(FMOD_STUDIO_SYSTEM *studiosystem, void **array, int capacity, int *count);
FMOD_RESULT FMOD_Studio_System_GetCPUUsage(FMOD_STUDIO_SYSTEM *studiosystem, FMOD_STUDIO_CPU_USAGE *usage);
FMOD_RESULT FMOD_Studio_System_GetBufferUsage(FMOD_STUDIO_SYSTEM *studiosystem, FMOD_STUDIO_BUFFER_USAGE *usage);
FMOD_RESULT FMOD_Studio_System_ResetBufferUsage(FMOD_STUDIO_SYSTEM *studiosystem);
FMOD_RESULT FMOD_Studio_System_SetCallback(FMOD_STUDIO_SYSTEM *studiosystem, FMOD_STUDIO_SYSTEM_CALLBACK callback, FMOD_STUDIO_SYSTEM_CALLBACK_TYPE callbackmask);
FMOD_RESULT FMOD_Studio_System_GetUserData(FMOD_STUDIO_SYSTEM *studiosystem, void **userdata);
FMOD_RESULT FMOD_Studio_System_SetUserData(FMOD_STUDIO_SYSTEM *studiosystem, void *userdata);
FMOD_RESULT FMOD_Studio_ParseID(const char *idString, FMOD_GUID *id);
FMOD_BOOL FMOD_Studio_VCA_IsValid(FMOD_STUDIO_VCA *vca);
FMOD_RESULT FMOD_Studio_VCA_GetID(FMOD_STUDIO_VCA *vca, FMOD_GUID *id);
FMOD_RESULT FMOD_Studio_VCA_GetPath(FMOD_STUDIO_VCA *vca, char *path, int size, int *retrieved);
FMOD_RESULT FMOD_Studio_VCA_GetVolume(FMOD_STUDIO_VCA *vca, float *volume, float *finalvolume);
FMOD_RESULT FMOD_Studio_VCA_SetVolume(FMOD_STUDIO_VCA *vca, float value);

/* ---- fmodvita extensions (not part of the FMOD ABI) -------------------- */

/* Register the Vorbis setup (codebook) packet that an FSB5 sample's
 * VORBISDATA crc32 refers to.  FSB5 Vorbis streams are headerless and the
 * setup packet lives in FMOD's own binary, not in the bank, so it has to be
 * supplied from outside.  Returns FMOD_OK, or FMOD_ERR_MEMORY. */
FMOD_RESULT FMODVita_RegisterVorbisSetup(unsigned int crc32,
                                         const void *setup_packet,
                                         unsigned int setup_len,
                                         int blocksize_short,
                                         int blocksize_long);

/* Load a whole registry file of the above (see docs/fmod-abi.md 6.5). */
FMOD_RESULT FMODVita_LoadVorbisSetupFile(const char *path);

#ifdef __cplusplus
}
#endif
#endif /* FMODVITA_FMOD_STUDIO_H */
