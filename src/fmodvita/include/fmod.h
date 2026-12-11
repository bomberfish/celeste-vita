/* fmod.h -- FMOD Core C ABI as consumed by Celeste 1.4.0.0's compiled-in
 * FMOD 1.10.20 C# bindings.  Generated from the decompiled [DllImport] set;
 * see docs/fmod-abi.md for the derivation and for which entry points the game
 * actually calls.  Layouts and enum values are ABI-identical to what the Mono
 * runtime will marshal -- do not "tidy" them.
 */
#ifndef FMODVITA_FMOD_H
#define FMODVITA_FMOD_H

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * Scalar ABI.  C# `bool` marshals as a 4-byte Win32 BOOL by default, both as a
 * parameter and as a return value.  Writing one byte through an `out bool`
 * leaves three bytes of garbage that Mono will read.
 * ---------------------------------------------------------------------- */
typedef int             FMOD_BOOL;

#define FMOD_VERSION            0x00011014  /* 69652 -- FMOD 1.10.20            */
#define FMOD_MAX_CHANNEL_WIDTH  32
#define FMOD_MAX_LISTENERS      8
#define FMOD_REVERB_MAXINSTANCES 4
#define FMOD_MAX_SYSTEMS        8

/* System.Guid marshals with the Windows GUID layout. */
typedef struct FMOD_GUID {
    unsigned int   Data1;
    unsigned short Data2;
    unsigned short Data3;
    unsigned char  Data4[8];
} FMOD_GUID;

typedef struct FMOD_VECTOR { float x, y, z; } FMOD_VECTOR;
typedef struct FMOD_3D_ATTRIBUTES {
    FMOD_VECTOR position, velocity, forward, up;
} FMOD_3D_ATTRIBUTES;
typedef struct FMOD_COMPLEX { float real, imag; } FMOD_COMPLEX;

/* Opaque handles.  Values must be stable and unique for the object's lifetime:
 * HandleBase compares and hashes the raw pointer. */
typedef struct FMOD_SYSTEM        FMOD_SYSTEM;
typedef struct FMOD_SOUND         FMOD_SOUND;
typedef struct FMOD_CHANNEL       FMOD_CHANNEL;
typedef struct FMOD_CHANNELGROUP  FMOD_CHANNELGROUP;
typedef struct FMOD_SOUNDGROUP    FMOD_SOUNDGROUP;
typedef struct FMOD_DSP           FMOD_DSP;
typedef struct FMOD_DSPCONNECTION FMOD_DSPCONNECTION;
typedef struct FMOD_GEOMETRY      FMOD_GEOMETRY;
typedef struct FMOD_REVERB3D      FMOD_REVERB3D;
typedef struct FMOD_SYNCPOINT     FMOD_SYNCPOINT;
typedef void                      FMOD_CHANNELCONTROL;

/* ---- FMOD_RESULT ------------------------------------------------------- */
typedef int FMOD_RESULT;
#define FMOD_OK                                  ((FMOD_RESULT)0)
#define FMOD_ERR_BADCOMMAND                      ((FMOD_RESULT)1)
#define FMOD_ERR_CHANNEL_ALLOC                   ((FMOD_RESULT)2)
#define FMOD_ERR_CHANNEL_STOLEN                  ((FMOD_RESULT)3)
#define FMOD_ERR_DMA                             ((FMOD_RESULT)4)
#define FMOD_ERR_DSP_CONNECTION                  ((FMOD_RESULT)5)
#define FMOD_ERR_DSP_DONTPROCESS                 ((FMOD_RESULT)6)
#define FMOD_ERR_DSP_FORMAT                      ((FMOD_RESULT)7)
#define FMOD_ERR_DSP_INUSE                       ((FMOD_RESULT)8)
#define FMOD_ERR_DSP_NOTFOUND                    ((FMOD_RESULT)9)
#define FMOD_ERR_DSP_RESERVED                    ((FMOD_RESULT)10)
#define FMOD_ERR_DSP_SILENCE                     ((FMOD_RESULT)11)
#define FMOD_ERR_DSP_TYPE                        ((FMOD_RESULT)12)
#define FMOD_ERR_FILE_BAD                        ((FMOD_RESULT)13)
#define FMOD_ERR_FILE_COULDNOTSEEK               ((FMOD_RESULT)14)
#define FMOD_ERR_FILE_DISKEJECTED                ((FMOD_RESULT)15)
#define FMOD_ERR_FILE_EOF                        ((FMOD_RESULT)16)
#define FMOD_ERR_FILE_ENDOFDATA                  ((FMOD_RESULT)17)
#define FMOD_ERR_FILE_NOTFOUND                   ((FMOD_RESULT)18)
#define FMOD_ERR_FORMAT                          ((FMOD_RESULT)19)
#define FMOD_ERR_HEADER_MISMATCH                 ((FMOD_RESULT)20)
#define FMOD_ERR_HTTP                            ((FMOD_RESULT)21)
#define FMOD_ERR_HTTP_ACCESS                     ((FMOD_RESULT)22)
#define FMOD_ERR_HTTP_PROXY_AUTH                 ((FMOD_RESULT)23)
#define FMOD_ERR_HTTP_SERVER_ERROR               ((FMOD_RESULT)24)
#define FMOD_ERR_HTTP_TIMEOUT                    ((FMOD_RESULT)25)
#define FMOD_ERR_INITIALIZATION                  ((FMOD_RESULT)26)
#define FMOD_ERR_INITIALIZED                     ((FMOD_RESULT)27)
#define FMOD_ERR_INTERNAL                        ((FMOD_RESULT)28)
#define FMOD_ERR_INVALID_FLOAT                   ((FMOD_RESULT)29)
#define FMOD_ERR_INVALID_HANDLE                  ((FMOD_RESULT)30)
#define FMOD_ERR_INVALID_PARAM                   ((FMOD_RESULT)31)
#define FMOD_ERR_INVALID_POSITION                ((FMOD_RESULT)32)
#define FMOD_ERR_INVALID_SPEAKER                 ((FMOD_RESULT)33)
#define FMOD_ERR_INVALID_SYNCPOINT               ((FMOD_RESULT)34)
#define FMOD_ERR_INVALID_THREAD                  ((FMOD_RESULT)35)
#define FMOD_ERR_INVALID_VECTOR                  ((FMOD_RESULT)36)
#define FMOD_ERR_MAXAUDIBLE                      ((FMOD_RESULT)37)
#define FMOD_ERR_MEMORY                          ((FMOD_RESULT)38)
#define FMOD_ERR_MEMORY_CANTPOINT                ((FMOD_RESULT)39)
#define FMOD_ERR_NEEDS3D                         ((FMOD_RESULT)40)
#define FMOD_ERR_NEEDSHARDWARE                   ((FMOD_RESULT)41)
#define FMOD_ERR_NET_CONNECT                     ((FMOD_RESULT)42)
#define FMOD_ERR_NET_SOCKET_ERROR                ((FMOD_RESULT)43)
#define FMOD_ERR_NET_URL                         ((FMOD_RESULT)44)
#define FMOD_ERR_NET_WOULD_BLOCK                 ((FMOD_RESULT)45)
#define FMOD_ERR_NOTREADY                        ((FMOD_RESULT)46)
#define FMOD_ERR_OUTPUT_ALLOCATED                ((FMOD_RESULT)47)
#define FMOD_ERR_OUTPUT_CREATEBUFFER             ((FMOD_RESULT)48)
#define FMOD_ERR_OUTPUT_DRIVERCALL               ((FMOD_RESULT)49)
#define FMOD_ERR_OUTPUT_FORMAT                   ((FMOD_RESULT)50)
#define FMOD_ERR_OUTPUT_INIT                     ((FMOD_RESULT)51)
#define FMOD_ERR_OUTPUT_NODRIVERS                ((FMOD_RESULT)52)
#define FMOD_ERR_PLUGIN                          ((FMOD_RESULT)53)
#define FMOD_ERR_PLUGIN_MISSING                  ((FMOD_RESULT)54)
#define FMOD_ERR_PLUGIN_RESOURCE                 ((FMOD_RESULT)55)
#define FMOD_ERR_PLUGIN_VERSION                  ((FMOD_RESULT)56)
#define FMOD_ERR_RECORD                          ((FMOD_RESULT)57)
#define FMOD_ERR_REVERB_CHANNELGROUP             ((FMOD_RESULT)58)
#define FMOD_ERR_REVERB_INSTANCE                 ((FMOD_RESULT)59)
#define FMOD_ERR_SUBSOUNDS                       ((FMOD_RESULT)60)
#define FMOD_ERR_SUBSOUND_ALLOCATED              ((FMOD_RESULT)61)
#define FMOD_ERR_SUBSOUND_CANTMOVE               ((FMOD_RESULT)62)
#define FMOD_ERR_TAGNOTFOUND                     ((FMOD_RESULT)63)
#define FMOD_ERR_TOOMANYCHANNELS                 ((FMOD_RESULT)64)
#define FMOD_ERR_TRUNCATED                       ((FMOD_RESULT)65)
#define FMOD_ERR_UNIMPLEMENTED                   ((FMOD_RESULT)66)
#define FMOD_ERR_UNINITIALIZED                   ((FMOD_RESULT)67)
#define FMOD_ERR_UNSUPPORTED                     ((FMOD_RESULT)68)
#define FMOD_ERR_VERSION                         ((FMOD_RESULT)69)
#define FMOD_ERR_EVENT_ALREADY_LOADED            ((FMOD_RESULT)70)
#define FMOD_ERR_EVENT_LIVEUPDATE_BUSY           ((FMOD_RESULT)71)
#define FMOD_ERR_EVENT_LIVEUPDATE_MISMATCH       ((FMOD_RESULT)72)
#define FMOD_ERR_EVENT_LIVEUPDATE_TIMEOUT        ((FMOD_RESULT)73)
#define FMOD_ERR_EVENT_NOTFOUND                  ((FMOD_RESULT)74)
#define FMOD_ERR_STUDIO_UNINITIALIZED            ((FMOD_RESULT)75)
#define FMOD_ERR_STUDIO_NOT_LOADED               ((FMOD_RESULT)76)
#define FMOD_ERR_INVALID_STRING                  ((FMOD_RESULT)77)
#define FMOD_ERR_ALREADY_LOCKED                  ((FMOD_RESULT)78)
#define FMOD_ERR_NOT_LOCKED                      ((FMOD_RESULT)79)
#define FMOD_ERR_RECORD_DISCONNECTED             ((FMOD_RESULT)80)
#define FMOD_ERR_TOOMANYSAMPLES                  ((FMOD_RESULT)81)

/* ---- enums ------------------------------------------------------------- */
typedef unsigned int FMOD_MODE;
#define FMOD_MODE_DEFAULT                                        ((FMOD_MODE)0)
#define FMOD_MODE_LOOP_OFF                                       ((FMOD_MODE)1)
#define FMOD_MODE_LOOP_NORMAL                                    ((FMOD_MODE)2)
#define FMOD_MODE_LOOP_BIDI                                      ((FMOD_MODE)4)
#define FMOD_MODE__2D                                            ((FMOD_MODE)8)
#define FMOD_MODE__3D                                            ((FMOD_MODE)16)
#define FMOD_MODE_CREATESTREAM                                   ((FMOD_MODE)128)
#define FMOD_MODE_CREATESAMPLE                                   ((FMOD_MODE)256)
#define FMOD_MODE_CREATECOMPRESSEDSAMPLE                         ((FMOD_MODE)512)
#define FMOD_MODE_OPENUSER                                       ((FMOD_MODE)1024)
#define FMOD_MODE_OPENMEMORY                                     ((FMOD_MODE)2048)
#define FMOD_MODE_OPENMEMORY_POINT                               ((FMOD_MODE)0x10000000)
#define FMOD_MODE_OPENRAW                                        ((FMOD_MODE)4096)
#define FMOD_MODE_OPENONLY                                       ((FMOD_MODE)8192)
#define FMOD_MODE_ACCURATETIME                                   ((FMOD_MODE)16384)
#define FMOD_MODE_MPEGSEARCH                                     ((FMOD_MODE)32768)
#define FMOD_MODE_NONBLOCKING                                    ((FMOD_MODE)0x10000)
#define FMOD_MODE_UNIQUE                                         ((FMOD_MODE)0x20000)
#define FMOD_MODE__3D_HEADRELATIVE                               ((FMOD_MODE)0x40000)
#define FMOD_MODE__3D_WORLDRELATIVE                              ((FMOD_MODE)0x80000)
#define FMOD_MODE__3D_INVERSEROLLOFF                             ((FMOD_MODE)0x100000)
#define FMOD_MODE__3D_LINEARROLLOFF                              ((FMOD_MODE)0x200000)
#define FMOD_MODE__3D_LINEARSQUAREROLLOFF                        ((FMOD_MODE)0x400000)
#define FMOD_MODE__3D_INVERSETAPEREDROLLOFF                      ((FMOD_MODE)0x800000)
#define FMOD_MODE__3D_CUSTOMROLLOFF                              ((FMOD_MODE)0x4000000)
#define FMOD_MODE__3D_IGNOREGEOMETRY                             ((FMOD_MODE)0x40000000)
#define FMOD_MODE_IGNORETAGS                                     ((FMOD_MODE)0x2000000)
#define FMOD_MODE_LOWMEM                                         ((FMOD_MODE)0x8000000)
#define FMOD_MODE_LOADSECONDARYRAM                               ((FMOD_MODE)0x20000000)
#define FMOD_MODE_VIRTUAL_PLAYFROMSTART                          ((FMOD_MODE)0x80000000)

typedef unsigned int FMOD_TIMEUNIT;
#define FMOD_TIMEUNIT_MS                                         ((FMOD_TIMEUNIT)1)
#define FMOD_TIMEUNIT_PCM                                        ((FMOD_TIMEUNIT)2)
#define FMOD_TIMEUNIT_PCMBYTES                                   ((FMOD_TIMEUNIT)4)
#define FMOD_TIMEUNIT_RAWBYTES                                   ((FMOD_TIMEUNIT)8)
#define FMOD_TIMEUNIT_PCMFRACTION                                ((FMOD_TIMEUNIT)16)
#define FMOD_TIMEUNIT_MODORDER                                   ((FMOD_TIMEUNIT)256)
#define FMOD_TIMEUNIT_MODROW                                     ((FMOD_TIMEUNIT)512)
#define FMOD_TIMEUNIT_MODPATTERN                                 ((FMOD_TIMEUNIT)1024)

typedef int FMOD_SPEAKER;
#define FMOD_SPEAKER_FRONT_LEFT                                  ((FMOD_SPEAKER)0)
#define FMOD_SPEAKER_FRONT_RIGHT                                 ((FMOD_SPEAKER)1)
#define FMOD_SPEAKER_FRONT_CENTER                                ((FMOD_SPEAKER)2)
#define FMOD_SPEAKER_LOW_FREQUENCY                               ((FMOD_SPEAKER)3)
#define FMOD_SPEAKER_SURROUND_LEFT                               ((FMOD_SPEAKER)4)
#define FMOD_SPEAKER_SURROUND_RIGHT                              ((FMOD_SPEAKER)5)
#define FMOD_SPEAKER_BACK_LEFT                                   ((FMOD_SPEAKER)6)
#define FMOD_SPEAKER_BACK_RIGHT                                  ((FMOD_SPEAKER)7)
#define FMOD_SPEAKER_TOP_FRONT_LEFT                              ((FMOD_SPEAKER)8)
#define FMOD_SPEAKER_TOP_FRONT_RIGHT                             ((FMOD_SPEAKER)9)
#define FMOD_SPEAKER_TOP_BACK_LEFT                               ((FMOD_SPEAKER)10)
#define FMOD_SPEAKER_TOP_BACK_RIGHT                              ((FMOD_SPEAKER)11)
#define FMOD_SPEAKER_MAX                                         ((FMOD_SPEAKER)12)

typedef int FMOD_SPEAKERMODE;
#define FMOD_SPEAKERMODE_DEFAULT                                 ((FMOD_SPEAKERMODE)0)
#define FMOD_SPEAKERMODE_RAW                                     ((FMOD_SPEAKERMODE)1)
#define FMOD_SPEAKERMODE_MONO                                    ((FMOD_SPEAKERMODE)2)
#define FMOD_SPEAKERMODE_STEREO                                  ((FMOD_SPEAKERMODE)3)
#define FMOD_SPEAKERMODE_QUAD                                    ((FMOD_SPEAKERMODE)4)
#define FMOD_SPEAKERMODE_SURROUND                                ((FMOD_SPEAKERMODE)5)
#define FMOD_SPEAKERMODE__5POINT1                                ((FMOD_SPEAKERMODE)6)
#define FMOD_SPEAKERMODE__7POINT1                                ((FMOD_SPEAKERMODE)7)
#define FMOD_SPEAKERMODE__7POINT1POINT4                          ((FMOD_SPEAKERMODE)8)
#define FMOD_SPEAKERMODE_MAX                                     ((FMOD_SPEAKERMODE)9)

typedef int FMOD_SOUND_FORMAT;
#define FMOD_SOUND_FORMAT_NONE                                   ((FMOD_SOUND_FORMAT)0)
#define FMOD_SOUND_FORMAT_PCM8                                   ((FMOD_SOUND_FORMAT)1)
#define FMOD_SOUND_FORMAT_PCM16                                  ((FMOD_SOUND_FORMAT)2)
#define FMOD_SOUND_FORMAT_PCM24                                  ((FMOD_SOUND_FORMAT)3)
#define FMOD_SOUND_FORMAT_PCM32                                  ((FMOD_SOUND_FORMAT)4)
#define FMOD_SOUND_FORMAT_PCMFLOAT                               ((FMOD_SOUND_FORMAT)5)
#define FMOD_SOUND_FORMAT_BITSTREAM                              ((FMOD_SOUND_FORMAT)6)
#define FMOD_SOUND_FORMAT_MAX                                    ((FMOD_SOUND_FORMAT)7)

typedef int FMOD_SOUND_TYPE;
#define FMOD_SOUND_TYPE_UNKNOWN                                  ((FMOD_SOUND_TYPE)0)
#define FMOD_SOUND_TYPE_AIFF                                     ((FMOD_SOUND_TYPE)1)
#define FMOD_SOUND_TYPE_ASF                                      ((FMOD_SOUND_TYPE)2)
#define FMOD_SOUND_TYPE_DLS                                      ((FMOD_SOUND_TYPE)3)
#define FMOD_SOUND_TYPE_FLAC                                     ((FMOD_SOUND_TYPE)4)
#define FMOD_SOUND_TYPE_FSB                                      ((FMOD_SOUND_TYPE)5)
#define FMOD_SOUND_TYPE_IT                                       ((FMOD_SOUND_TYPE)6)
#define FMOD_SOUND_TYPE_MIDI                                     ((FMOD_SOUND_TYPE)7)
#define FMOD_SOUND_TYPE_MOD                                      ((FMOD_SOUND_TYPE)8)
#define FMOD_SOUND_TYPE_MPEG                                     ((FMOD_SOUND_TYPE)9)
#define FMOD_SOUND_TYPE_OGGVORBIS                                ((FMOD_SOUND_TYPE)10)
#define FMOD_SOUND_TYPE_PLAYLIST                                 ((FMOD_SOUND_TYPE)11)
#define FMOD_SOUND_TYPE_RAW                                      ((FMOD_SOUND_TYPE)12)
#define FMOD_SOUND_TYPE_S3M                                      ((FMOD_SOUND_TYPE)13)
#define FMOD_SOUND_TYPE_USER                                     ((FMOD_SOUND_TYPE)14)
#define FMOD_SOUND_TYPE_WAV                                      ((FMOD_SOUND_TYPE)15)
#define FMOD_SOUND_TYPE_XM                                       ((FMOD_SOUND_TYPE)16)
#define FMOD_SOUND_TYPE_XMA                                      ((FMOD_SOUND_TYPE)17)
#define FMOD_SOUND_TYPE_AUDIOQUEUE                               ((FMOD_SOUND_TYPE)18)
#define FMOD_SOUND_TYPE_AT9                                      ((FMOD_SOUND_TYPE)19)
#define FMOD_SOUND_TYPE_VORBIS                                   ((FMOD_SOUND_TYPE)20)
#define FMOD_SOUND_TYPE_MEDIA_FOUNDATION                         ((FMOD_SOUND_TYPE)21)
#define FMOD_SOUND_TYPE_MEDIACODEC                               ((FMOD_SOUND_TYPE)22)
#define FMOD_SOUND_TYPE_FADPCM                                   ((FMOD_SOUND_TYPE)23)
#define FMOD_SOUND_TYPE_MAX                                      ((FMOD_SOUND_TYPE)24)

typedef int FMOD_OPENSTATE;
#define FMOD_OPENSTATE_READY                                     ((FMOD_OPENSTATE)0)
#define FMOD_OPENSTATE_LOADING                                   ((FMOD_OPENSTATE)1)
#define FMOD_OPENSTATE_ERROR                                     ((FMOD_OPENSTATE)2)
#define FMOD_OPENSTATE_CONNECTING                                ((FMOD_OPENSTATE)3)
#define FMOD_OPENSTATE_BUFFERING                                 ((FMOD_OPENSTATE)4)
#define FMOD_OPENSTATE_SEEKING                                   ((FMOD_OPENSTATE)5)
#define FMOD_OPENSTATE_PLAYING                                   ((FMOD_OPENSTATE)6)
#define FMOD_OPENSTATE_SETPOSITION                               ((FMOD_OPENSTATE)7)
#define FMOD_OPENSTATE_MAX                                       ((FMOD_OPENSTATE)8)

typedef unsigned int FMOD_DRIVER_STATE;
#define FMOD_DRIVER_STATE_CONNECTED                              ((FMOD_DRIVER_STATE)1)
#define FMOD_DRIVER_STATE_DEFAULT                                ((FMOD_DRIVER_STATE)2)

typedef int FMOD_OUTPUTTYPE;
#define FMOD_OUTPUTTYPE_AUTODETECT                               ((FMOD_OUTPUTTYPE)0)
#define FMOD_OUTPUTTYPE_UNKNOWN                                  ((FMOD_OUTPUTTYPE)1)
#define FMOD_OUTPUTTYPE_NOSOUND                                  ((FMOD_OUTPUTTYPE)2)
#define FMOD_OUTPUTTYPE_WAVWRITER                                ((FMOD_OUTPUTTYPE)3)
#define FMOD_OUTPUTTYPE_NOSOUND_NRT                              ((FMOD_OUTPUTTYPE)4)
#define FMOD_OUTPUTTYPE_WAVWRITER_NRT                            ((FMOD_OUTPUTTYPE)5)
#define FMOD_OUTPUTTYPE_DSOUND                                   ((FMOD_OUTPUTTYPE)6)
#define FMOD_OUTPUTTYPE_WINMM                                    ((FMOD_OUTPUTTYPE)7)
#define FMOD_OUTPUTTYPE_WASAPI                                   ((FMOD_OUTPUTTYPE)8)
#define FMOD_OUTPUTTYPE_ASIO                                     ((FMOD_OUTPUTTYPE)9)
#define FMOD_OUTPUTTYPE_PULSEAUDIO                               ((FMOD_OUTPUTTYPE)10)
#define FMOD_OUTPUTTYPE_ALSA                                     ((FMOD_OUTPUTTYPE)11)
#define FMOD_OUTPUTTYPE_COREAUDIO                                ((FMOD_OUTPUTTYPE)12)
#define FMOD_OUTPUTTYPE_XAUDIO                                   ((FMOD_OUTPUTTYPE)13)
#define FMOD_OUTPUTTYPE_PS3                                      ((FMOD_OUTPUTTYPE)14)
#define FMOD_OUTPUTTYPE_AUDIOTRACK                               ((FMOD_OUTPUTTYPE)15)
#define FMOD_OUTPUTTYPE_OPENSL                                   ((FMOD_OUTPUTTYPE)16)
#define FMOD_OUTPUTTYPE_WIIU                                     ((FMOD_OUTPUTTYPE)17)
#define FMOD_OUTPUTTYPE_AUDIOOUT                                 ((FMOD_OUTPUTTYPE)18)
#define FMOD_OUTPUTTYPE_AUDIO3D                                  ((FMOD_OUTPUTTYPE)19)
#define FMOD_OUTPUTTYPE_ATMOS                                    ((FMOD_OUTPUTTYPE)20)
#define FMOD_OUTPUTTYPE_WEBAUDIO                                 ((FMOD_OUTPUTTYPE)21)
#define FMOD_OUTPUTTYPE_NNAUDIO                                  ((FMOD_OUTPUTTYPE)22)
#define FMOD_OUTPUTTYPE_WINSONIC                                 ((FMOD_OUTPUTTYPE)23)
#define FMOD_OUTPUTTYPE_MAX                                      ((FMOD_OUTPUTTYPE)24)

typedef int FMOD_PLUGINTYPE;
#define FMOD_PLUGINTYPE_OUTPUT                                   ((FMOD_PLUGINTYPE)0)
#define FMOD_PLUGINTYPE_CODEC                                    ((FMOD_PLUGINTYPE)1)
#define FMOD_PLUGINTYPE_DSP                                      ((FMOD_PLUGINTYPE)2)
#define FMOD_PLUGINTYPE_MAX                                      ((FMOD_PLUGINTYPE)3)

typedef int FMOD_SOUNDGROUP_BEHAVIOR;
#define FMOD_SOUNDGROUP_BEHAVIOR_BEHAVIOR_FAIL                   ((FMOD_SOUNDGROUP_BEHAVIOR)0)
#define FMOD_SOUNDGROUP_BEHAVIOR_BEHAVIOR_MUTE                   ((FMOD_SOUNDGROUP_BEHAVIOR)1)
#define FMOD_SOUNDGROUP_BEHAVIOR_BEHAVIOR_STEALLOWEST            ((FMOD_SOUNDGROUP_BEHAVIOR)2)
#define FMOD_SOUNDGROUP_BEHAVIOR_MAX                             ((FMOD_SOUNDGROUP_BEHAVIOR)3)

typedef unsigned int FMOD_CHANNELMASK;
#define FMOD_CHANNELMASK_FRONT_LEFT                              ((FMOD_CHANNELMASK)1)
#define FMOD_CHANNELMASK_FRONT_RIGHT                             ((FMOD_CHANNELMASK)2)
#define FMOD_CHANNELMASK_FRONT_CENTER                            ((FMOD_CHANNELMASK)4)
#define FMOD_CHANNELMASK_LOW_FREQUENCY                           ((FMOD_CHANNELMASK)8)
#define FMOD_CHANNELMASK_SURROUND_LEFT                           ((FMOD_CHANNELMASK)16)
#define FMOD_CHANNELMASK_SURROUND_RIGHT                          ((FMOD_CHANNELMASK)32)
#define FMOD_CHANNELMASK_BACK_LEFT                               ((FMOD_CHANNELMASK)64)
#define FMOD_CHANNELMASK_BACK_RIGHT                              ((FMOD_CHANNELMASK)128)
#define FMOD_CHANNELMASK_BACK_CENTER                             ((FMOD_CHANNELMASK)256)
#define FMOD_CHANNELMASK_MONO                                    ((FMOD_CHANNELMASK)1)
#define FMOD_CHANNELMASK_STEREO                                  ((FMOD_CHANNELMASK)3)
#define FMOD_CHANNELMASK_LRC                                     ((FMOD_CHANNELMASK)7)
#define FMOD_CHANNELMASK_QUAD                                    ((FMOD_CHANNELMASK)51)
#define FMOD_CHANNELMASK_SURROUND                                ((FMOD_CHANNELMASK)55)
#define FMOD_CHANNELMASK__5POINT1                                ((FMOD_CHANNELMASK)63)
#define FMOD_CHANNELMASK__5POINT1_REARS                          ((FMOD_CHANNELMASK)207)
#define FMOD_CHANNELMASK__7POINT0                                ((FMOD_CHANNELMASK)247)
#define FMOD_CHANNELMASK__7POINT1                                ((FMOD_CHANNELMASK)255)

typedef unsigned int FMOD_DEBUG_FLAGS;
#define FMOD_DEBUG_FLAGS_NONE                                    ((FMOD_DEBUG_FLAGS)0)
#define FMOD_DEBUG_FLAGS_ERROR                                   ((FMOD_DEBUG_FLAGS)1)
#define FMOD_DEBUG_FLAGS_WARNING                                 ((FMOD_DEBUG_FLAGS)2)
#define FMOD_DEBUG_FLAGS_LOG                                     ((FMOD_DEBUG_FLAGS)4)
#define FMOD_DEBUG_FLAGS_TYPE_MEMORY                             ((FMOD_DEBUG_FLAGS)256)
#define FMOD_DEBUG_FLAGS_TYPE_FILE                               ((FMOD_DEBUG_FLAGS)512)
#define FMOD_DEBUG_FLAGS_TYPE_CODEC                              ((FMOD_DEBUG_FLAGS)1024)
#define FMOD_DEBUG_FLAGS_TYPE_TRACE                              ((FMOD_DEBUG_FLAGS)2048)
#define FMOD_DEBUG_FLAGS_DISPLAY_TIMESTAMPS                      ((FMOD_DEBUG_FLAGS)0x10000)
#define FMOD_DEBUG_FLAGS_DISPLAY_LINENUMBERS                     ((FMOD_DEBUG_FLAGS)0x20000)
#define FMOD_DEBUG_FLAGS_DISPLAY_THREAD                          ((FMOD_DEBUG_FLAGS)0x40000)

typedef int FMOD_DEBUG_MODE;
#define FMOD_DEBUG_MODE_TTY                                      ((FMOD_DEBUG_MODE)0)
#define FMOD_DEBUG_MODE_FILE                                     ((FMOD_DEBUG_MODE)1)
#define FMOD_DEBUG_MODE_CALLBACK                                 ((FMOD_DEBUG_MODE)2)

typedef int FMOD_DSPCONNECTION_TYPE;
#define FMOD_DSPCONNECTION_TYPE_STANDARD                         ((FMOD_DSPCONNECTION_TYPE)0)
#define FMOD_DSPCONNECTION_TYPE_SIDECHAIN                        ((FMOD_DSPCONNECTION_TYPE)1)
#define FMOD_DSPCONNECTION_TYPE_SEND                             ((FMOD_DSPCONNECTION_TYPE)2)
#define FMOD_DSPCONNECTION_TYPE_SEND_SIDECHAIN                   ((FMOD_DSPCONNECTION_TYPE)3)
#define FMOD_DSPCONNECTION_TYPE_MAX                              ((FMOD_DSPCONNECTION_TYPE)4)

typedef int FMOD_DSP_TYPE;
#define FMOD_DSP_TYPE_UNKNOWN                                    ((FMOD_DSP_TYPE)0)
#define FMOD_DSP_TYPE_MIXER                                      ((FMOD_DSP_TYPE)1)
#define FMOD_DSP_TYPE_OSCILLATOR                                 ((FMOD_DSP_TYPE)2)
#define FMOD_DSP_TYPE_LOWPASS                                    ((FMOD_DSP_TYPE)3)
#define FMOD_DSP_TYPE_ITLOWPASS                                  ((FMOD_DSP_TYPE)4)
#define FMOD_DSP_TYPE_HIGHPASS                                   ((FMOD_DSP_TYPE)5)
#define FMOD_DSP_TYPE_ECHO                                       ((FMOD_DSP_TYPE)6)
#define FMOD_DSP_TYPE_FADER                                      ((FMOD_DSP_TYPE)7)
#define FMOD_DSP_TYPE_FLANGE                                     ((FMOD_DSP_TYPE)8)
#define FMOD_DSP_TYPE_DISTORTION                                 ((FMOD_DSP_TYPE)9)
#define FMOD_DSP_TYPE_NORMALIZE                                  ((FMOD_DSP_TYPE)10)
#define FMOD_DSP_TYPE_LIMITER                                    ((FMOD_DSP_TYPE)11)
#define FMOD_DSP_TYPE_PARAMEQ                                    ((FMOD_DSP_TYPE)12)
#define FMOD_DSP_TYPE_PITCHSHIFT                                 ((FMOD_DSP_TYPE)13)
#define FMOD_DSP_TYPE_CHORUS                                     ((FMOD_DSP_TYPE)14)
#define FMOD_DSP_TYPE_VSTPLUGIN                                  ((FMOD_DSP_TYPE)15)
#define FMOD_DSP_TYPE_WINAMPPLUGIN                               ((FMOD_DSP_TYPE)16)
#define FMOD_DSP_TYPE_ITECHO                                     ((FMOD_DSP_TYPE)17)
#define FMOD_DSP_TYPE_COMPRESSOR                                 ((FMOD_DSP_TYPE)18)
#define FMOD_DSP_TYPE_SFXREVERB                                  ((FMOD_DSP_TYPE)19)
#define FMOD_DSP_TYPE_LOWPASS_SIMPLE                             ((FMOD_DSP_TYPE)20)
#define FMOD_DSP_TYPE_DELAY                                      ((FMOD_DSP_TYPE)21)
#define FMOD_DSP_TYPE_TREMOLO                                    ((FMOD_DSP_TYPE)22)
#define FMOD_DSP_TYPE_LADSPAPLUGIN                               ((FMOD_DSP_TYPE)23)
#define FMOD_DSP_TYPE_SEND                                       ((FMOD_DSP_TYPE)24)
#define FMOD_DSP_TYPE_RETURN                                     ((FMOD_DSP_TYPE)25)
#define FMOD_DSP_TYPE_HIGHPASS_SIMPLE                            ((FMOD_DSP_TYPE)26)
#define FMOD_DSP_TYPE_PAN                                        ((FMOD_DSP_TYPE)27)
#define FMOD_DSP_TYPE_THREE_EQ                                   ((FMOD_DSP_TYPE)28)
#define FMOD_DSP_TYPE_FFT                                        ((FMOD_DSP_TYPE)29)
#define FMOD_DSP_TYPE_LOUDNESS_METER                             ((FMOD_DSP_TYPE)30)
#define FMOD_DSP_TYPE_ENVELOPEFOLLOWER                           ((FMOD_DSP_TYPE)31)
#define FMOD_DSP_TYPE_CONVOLUTIONREVERB                          ((FMOD_DSP_TYPE)32)
#define FMOD_DSP_TYPE_CHANNELMIX                                 ((FMOD_DSP_TYPE)33)
#define FMOD_DSP_TYPE_TRANSCEIVER                                ((FMOD_DSP_TYPE)34)
#define FMOD_DSP_TYPE_OBJECTPAN                                  ((FMOD_DSP_TYPE)35)
#define FMOD_DSP_TYPE_MULTIBAND_EQ                               ((FMOD_DSP_TYPE)36)

typedef unsigned int FMOD_MEMORY_TYPE;
#define FMOD_MEMORY_TYPE_NORMAL                                  ((FMOD_MEMORY_TYPE)0)
#define FMOD_MEMORY_TYPE_STREAM_FILE                             ((FMOD_MEMORY_TYPE)1)
#define FMOD_MEMORY_TYPE_STREAM_DECODE                           ((FMOD_MEMORY_TYPE)2)
#define FMOD_MEMORY_TYPE_SAMPLEDATA                              ((FMOD_MEMORY_TYPE)4)
#define FMOD_MEMORY_TYPE_DSP_BUFFER                              ((FMOD_MEMORY_TYPE)8)
#define FMOD_MEMORY_TYPE_PLUGIN                                  ((FMOD_MEMORY_TYPE)16)
#define FMOD_MEMORY_TYPE_XBOX360_PHYSICAL                        ((FMOD_MEMORY_TYPE)0x100000)
#define FMOD_MEMORY_TYPE_PERSISTENT                              ((FMOD_MEMORY_TYPE)0x200000)
#define FMOD_MEMORY_TYPE_SECONDARY                               ((FMOD_MEMORY_TYPE)0x400000)
#define FMOD_MEMORY_TYPE_ALL                                     ((FMOD_MEMORY_TYPE)0xffffffff)

typedef unsigned int FMOD_INITFLAGS;
#define FMOD_INITFLAGS_NORMAL                                    ((FMOD_INITFLAGS)0)
#define FMOD_INITFLAGS_STREAM_FROM_UPDATE                        ((FMOD_INITFLAGS)1)
#define FMOD_INITFLAGS_MIX_FROM_UPDATE                           ((FMOD_INITFLAGS)2)
#define FMOD_INITFLAGS__3D_RIGHTHANDED                           ((FMOD_INITFLAGS)4)
#define FMOD_INITFLAGS_CHANNEL_LOWPASS                           ((FMOD_INITFLAGS)256)
#define FMOD_INITFLAGS_CHANNEL_DISTANCEFILTER                    ((FMOD_INITFLAGS)512)
#define FMOD_INITFLAGS_PROFILE_ENABLE                            ((FMOD_INITFLAGS)0x10000)
#define FMOD_INITFLAGS_VOL0_BECOMES_VIRTUAL                      ((FMOD_INITFLAGS)0x20000)
#define FMOD_INITFLAGS_GEOMETRY_USECLOSEST                       ((FMOD_INITFLAGS)0x40000)
#define FMOD_INITFLAGS_PREFER_DOLBY_DOWNMIX                      ((FMOD_INITFLAGS)0x80000)
#define FMOD_INITFLAGS_THREAD_UNSAFE                             ((FMOD_INITFLAGS)0x100000)
#define FMOD_INITFLAGS_PROFILE_METER_ALL                         ((FMOD_INITFLAGS)0x200000)
#define FMOD_INITFLAGS_DISABLE_SRS_HIGHPASSFILTER                ((FMOD_INITFLAGS)0x400000)

typedef int FMOD_CHANNELORDER;
#define FMOD_CHANNELORDER_DEFAULT                                ((FMOD_CHANNELORDER)0)
#define FMOD_CHANNELORDER_WAVEFORMAT                             ((FMOD_CHANNELORDER)1)
#define FMOD_CHANNELORDER_PROTOOLS                               ((FMOD_CHANNELORDER)2)
#define FMOD_CHANNELORDER_ALLMONO                                ((FMOD_CHANNELORDER)3)
#define FMOD_CHANNELORDER_ALLSTEREO                              ((FMOD_CHANNELORDER)4)
#define FMOD_CHANNELORDER_ALSA                                   ((FMOD_CHANNELORDER)5)
#define FMOD_CHANNELORDER_MAX                                    ((FMOD_CHANNELORDER)6)

typedef int FMOD_DSP_RESAMPLER;
#define FMOD_DSP_RESAMPLER_DEFAULT                               ((FMOD_DSP_RESAMPLER)0)
#define FMOD_DSP_RESAMPLER_NOINTERP                              ((FMOD_DSP_RESAMPLER)1)
#define FMOD_DSP_RESAMPLER_LINEAR                                ((FMOD_DSP_RESAMPLER)2)
#define FMOD_DSP_RESAMPLER_CUBIC                                 ((FMOD_DSP_RESAMPLER)3)
#define FMOD_DSP_RESAMPLER_SPLINE                                ((FMOD_DSP_RESAMPLER)4)
#define FMOD_DSP_RESAMPLER_MAX                                   ((FMOD_DSP_RESAMPLER)5)

typedef int FMOD_TAGTYPE;
#define FMOD_TAGTYPE_UNKNOWN                                     ((FMOD_TAGTYPE)0)
#define FMOD_TAGTYPE_ID3V1                                       ((FMOD_TAGTYPE)1)
#define FMOD_TAGTYPE_ID3V2                                       ((FMOD_TAGTYPE)2)
#define FMOD_TAGTYPE_VORBISCOMMENT                               ((FMOD_TAGTYPE)3)
#define FMOD_TAGTYPE_SHOUTCAST                                   ((FMOD_TAGTYPE)4)
#define FMOD_TAGTYPE_ICECAST                                     ((FMOD_TAGTYPE)5)
#define FMOD_TAGTYPE_ASF                                         ((FMOD_TAGTYPE)6)
#define FMOD_TAGTYPE_MIDI                                        ((FMOD_TAGTYPE)7)
#define FMOD_TAGTYPE_PLAYLIST                                    ((FMOD_TAGTYPE)8)
#define FMOD_TAGTYPE_FMOD                                        ((FMOD_TAGTYPE)9)
#define FMOD_TAGTYPE_USER                                        ((FMOD_TAGTYPE)10)
#define FMOD_TAGTYPE_MAX                                         ((FMOD_TAGTYPE)11)

typedef int FMOD_TAGDATATYPE;
#define FMOD_TAGDATATYPE_BINARY                                  ((FMOD_TAGDATATYPE)0)
#define FMOD_TAGDATATYPE_INT                                     ((FMOD_TAGDATATYPE)1)
#define FMOD_TAGDATATYPE_FLOAT                                   ((FMOD_TAGDATATYPE)2)
#define FMOD_TAGDATATYPE_STRING                                  ((FMOD_TAGDATATYPE)3)
#define FMOD_TAGDATATYPE_STRING_UTF16                            ((FMOD_TAGDATATYPE)4)
#define FMOD_TAGDATATYPE_STRING_UTF16BE                          ((FMOD_TAGDATATYPE)5)
#define FMOD_TAGDATATYPE_STRING_UTF8                             ((FMOD_TAGDATATYPE)6)
#define FMOD_TAGDATATYPE_CDTOC                                   ((FMOD_TAGDATATYPE)7)
#define FMOD_TAGDATATYPE_MAX                                     ((FMOD_TAGDATATYPE)8)

typedef int FMOD_CHANNELCONTROL_TYPE;
#define FMOD_CHANNELCONTROL_TYPE_CHANNEL                         ((FMOD_CHANNELCONTROL_TYPE)0)
#define FMOD_CHANNELCONTROL_TYPE_CHANNELGROUP                    ((FMOD_CHANNELCONTROL_TYPE)1)

typedef int FMOD_CHANNELCONTROL_CALLBACK_TYPE;
#define FMOD_CHANNELCONTROL_CALLBACK_TYPE_END                    ((FMOD_CHANNELCONTROL_CALLBACK_TYPE)0)
#define FMOD_CHANNELCONTROL_CALLBACK_TYPE_VIRTUALVOICE           ((FMOD_CHANNELCONTROL_CALLBACK_TYPE)1)
#define FMOD_CHANNELCONTROL_CALLBACK_TYPE_SYNCPOINT              ((FMOD_CHANNELCONTROL_CALLBACK_TYPE)2)
#define FMOD_CHANNELCONTROL_CALLBACK_TYPE_OCCLUSION              ((FMOD_CHANNELCONTROL_CALLBACK_TYPE)3)
#define FMOD_CHANNELCONTROL_CALLBACK_TYPE_MAX                    ((FMOD_CHANNELCONTROL_CALLBACK_TYPE)4)

typedef unsigned int FMOD_SYSTEM_CALLBACK_TYPE;
#define FMOD_SYSTEM_CALLBACK_TYPE_DEVICELISTCHANGED              ((FMOD_SYSTEM_CALLBACK_TYPE)1)
#define FMOD_SYSTEM_CALLBACK_TYPE_DEVICELOST                     ((FMOD_SYSTEM_CALLBACK_TYPE)2)
#define FMOD_SYSTEM_CALLBACK_TYPE_MEMORYALLOCATIONFAILED         ((FMOD_SYSTEM_CALLBACK_TYPE)4)
#define FMOD_SYSTEM_CALLBACK_TYPE_THREADCREATED                  ((FMOD_SYSTEM_CALLBACK_TYPE)8)
#define FMOD_SYSTEM_CALLBACK_TYPE_BADDSPCONNECTION               ((FMOD_SYSTEM_CALLBACK_TYPE)16)
#define FMOD_SYSTEM_CALLBACK_TYPE_PREMIX                         ((FMOD_SYSTEM_CALLBACK_TYPE)32)
#define FMOD_SYSTEM_CALLBACK_TYPE_POSTMIX                        ((FMOD_SYSTEM_CALLBACK_TYPE)64)
#define FMOD_SYSTEM_CALLBACK_TYPE_ERROR                          ((FMOD_SYSTEM_CALLBACK_TYPE)128)
#define FMOD_SYSTEM_CALLBACK_TYPE_MIDMIX                         ((FMOD_SYSTEM_CALLBACK_TYPE)256)
#define FMOD_SYSTEM_CALLBACK_TYPE_THREADDESTROYED                ((FMOD_SYSTEM_CALLBACK_TYPE)512)
#define FMOD_SYSTEM_CALLBACK_TYPE_PREUPDATE                      ((FMOD_SYSTEM_CALLBACK_TYPE)1024)
#define FMOD_SYSTEM_CALLBACK_TYPE_POSTUPDATE                     ((FMOD_SYSTEM_CALLBACK_TYPE)2048)
#define FMOD_SYSTEM_CALLBACK_TYPE_RECORDLISTCHANGED              ((FMOD_SYSTEM_CALLBACK_TYPE)4096)
#define FMOD_SYSTEM_CALLBACK_TYPE_ALL                            ((FMOD_SYSTEM_CALLBACK_TYPE)0xffffffff)

typedef int FMOD_DSP_PARAMETER_TYPE;
#define FMOD_DSP_PARAMETER_TYPE_FLOAT                            ((FMOD_DSP_PARAMETER_TYPE)0)
#define FMOD_DSP_PARAMETER_TYPE_INT                              ((FMOD_DSP_PARAMETER_TYPE)1)
#define FMOD_DSP_PARAMETER_TYPE_BOOL                             ((FMOD_DSP_PARAMETER_TYPE)2)
#define FMOD_DSP_PARAMETER_TYPE_DATA                             ((FMOD_DSP_PARAMETER_TYPE)3)

typedef int FMOD_DSP_PROCESS_OPERATION;
#define FMOD_DSP_PROCESS_OPERATION_PROCESS_PERFORM               ((FMOD_DSP_PROCESS_OPERATION)0)
#define FMOD_DSP_PROCESS_OPERATION_PROCESS_QUERY                 ((FMOD_DSP_PROCESS_OPERATION)1)

typedef int FMOD_ERRORCALLBACK_INSTANCETYPE;
#define FMOD_ERRORCALLBACK_INSTANCETYPE_NONE                     ((FMOD_ERRORCALLBACK_INSTANCETYPE)0)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_SYSTEM                   ((FMOD_ERRORCALLBACK_INSTANCETYPE)1)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_CHANNEL                  ((FMOD_ERRORCALLBACK_INSTANCETYPE)2)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_CHANNELGROUP             ((FMOD_ERRORCALLBACK_INSTANCETYPE)3)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_CHANNELCONTROL           ((FMOD_ERRORCALLBACK_INSTANCETYPE)4)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_SOUND                    ((FMOD_ERRORCALLBACK_INSTANCETYPE)5)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_SOUNDGROUP               ((FMOD_ERRORCALLBACK_INSTANCETYPE)6)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_DSP                      ((FMOD_ERRORCALLBACK_INSTANCETYPE)7)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_DSPCONNECTION            ((FMOD_ERRORCALLBACK_INSTANCETYPE)8)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_GEOMETRY                 ((FMOD_ERRORCALLBACK_INSTANCETYPE)9)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_REVERB3D                 ((FMOD_ERRORCALLBACK_INSTANCETYPE)10)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_STUDIO_SYSTEM            ((FMOD_ERRORCALLBACK_INSTANCETYPE)11)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_STUDIO_EVENTDESCRIPTION  ((FMOD_ERRORCALLBACK_INSTANCETYPE)12)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_STUDIO_EVENTINSTANCE     ((FMOD_ERRORCALLBACK_INSTANCETYPE)13)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_STUDIO_PARAMETERINSTANCE ((FMOD_ERRORCALLBACK_INSTANCETYPE)14)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_STUDIO_BUS               ((FMOD_ERRORCALLBACK_INSTANCETYPE)15)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_STUDIO_VCA               ((FMOD_ERRORCALLBACK_INSTANCETYPE)16)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_STUDIO_BANK              ((FMOD_ERRORCALLBACK_INSTANCETYPE)17)
#define FMOD_ERRORCALLBACK_INSTANCETYPE_STUDIO_COMMANDREPLAY     ((FMOD_ERRORCALLBACK_INSTANCETYPE)18)


/* FMOD_CHANNELCONTROL_DSP_INDEX / FMOD_PORT_INDEX are constants, not types. */
#define FMOD_CHANNELCONTROL_DSP_HEAD   (-1)
#define FMOD_CHANNELCONTROL_DSP_FADER  (-2)
#define FMOD_CHANNELCONTROL_DSP_TAIL   (-3)
#define FMOD_PORT_INDEX_NONE           (0xFFFFFFFFFFFFFFFFULL)

/* ---- callbacks --------------------------------------------------------- */
typedef FMOD_RESULT (*FMOD_DEBUG_CALLBACK)(FMOD_DEBUG_FLAGS flags, const char *file, int line, const char *func, const char *message);
typedef FMOD_RESULT (*FMOD_SYSTEM_CALLBACK)(FMOD_SYSTEM *system, FMOD_SYSTEM_CALLBACK_TYPE type, void *cmddata1, void *cmddata2, void *userdata);
typedef FMOD_RESULT (*FMOD_CHANNEL_CALLBACK)(void *channelcontrol, FMOD_CHANNELCONTROL_TYPE controltype, FMOD_CHANNELCONTROL_CALLBACK_TYPE callbacktype, void *commanddata1, void *commanddata2);
typedef FMOD_RESULT (*FMOD_SOUND_NONBLOCKCALLBACK)(FMOD_SOUND *sound, FMOD_RESULT result);
typedef FMOD_RESULT (*FMOD_SOUND_PCMREADCALLBACK)(FMOD_SOUND *sound, void *data, unsigned int datalen);
typedef FMOD_RESULT (*FMOD_SOUND_PCMSETPOSCALLBACK)(FMOD_SOUND *sound, int subsound, unsigned int position, FMOD_TIMEUNIT postype);
typedef FMOD_RESULT (*FMOD_FILE_OPENCALLBACK)(const char *name, unsigned int *filesize, void **handle, void *userdata);
typedef FMOD_RESULT (*FMOD_FILE_CLOSECALLBACK)(void *handle, void *userdata);
typedef FMOD_RESULT (*FMOD_FILE_READCALLBACK)(void *handle, void *buffer, unsigned int sizebytes, unsigned int *bytesread, void *userdata);
typedef FMOD_RESULT (*FMOD_FILE_SEEKCALLBACK)(void *handle, unsigned int pos, void *userdata);
typedef FMOD_RESULT (*FMOD_FILE_ASYNCREADCALLBACK)(void *info, void *userdata);
typedef FMOD_RESULT (*FMOD_FILE_ASYNCCANCELCALLBACK)(void *info, void *userdata);
typedef FMOD_RESULT (*FMOD_ASYNCREADINFO_DONE_CALLBACK)(void *info, FMOD_RESULT result);
typedef void *      (*FMOD_MEMORY_ALLOC_CALLBACK)(unsigned int size, FMOD_MEMORY_TYPE type, const char *sourcestr);
typedef void *      (*FMOD_MEMORY_REALLOC_CALLBACK)(void *ptr, unsigned int size, FMOD_MEMORY_TYPE type, const char *sourcestr);
typedef void        (*FMOD_MEMORY_FREE_CALLBACK)(void *ptr, FMOD_MEMORY_TYPE type, const char *sourcestr);
typedef float       (*FMOD_CB_3D_ROLLOFFCALLBACK)(FMOD_CHANNELCONTROL *channelcontrol, float distance);
typedef FMOD_RESULT (*FMOD_DSP_CREATECALLBACK)(void *dsp_state);
typedef FMOD_RESULT (*FMOD_DSP_RELEASECALLBACK)(void *dsp_state);
typedef FMOD_RESULT (*FMOD_DSP_RESETCALLBACK)(void *dsp_state);
typedef FMOD_RESULT (*FMOD_DSP_READCALLBACK)(void *dsp_state, float *inbuffer, float *outbuffer, unsigned int length, int inchannels, int *outchannels);
typedef FMOD_RESULT (*FMOD_DSP_PROCESS_CALLBACK)(void *dsp_state, unsigned int length, const void *inbufferarray, void *outbufferarray, FMOD_BOOL inputsidle, FMOD_DSP_PROCESS_OPERATION op);
typedef FMOD_RESULT (*FMOD_DSP_SETPOSITIONCALLBACK)(void *dsp_state, unsigned int pos);
typedef FMOD_RESULT (*FMOD_DSP_SETPARAM_FLOAT_CALLBACK)(void *dsp_state, int index, float value);
typedef FMOD_RESULT (*FMOD_DSP_SETPARAM_INT_CALLBACK)(void *dsp_state, int index, int value);
typedef FMOD_RESULT (*FMOD_DSP_SETPARAM_BOOL_CALLBACK)(void *dsp_state, int index, FMOD_BOOL value);
typedef FMOD_RESULT (*FMOD_DSP_SETPARAM_DATA_CALLBACK)(void *dsp_state, int index, void *data, unsigned int length);
typedef FMOD_RESULT (*FMOD_DSP_GETPARAM_FLOAT_CALLBACK)(void *dsp_state, int index, float *value, char *valuestr);
typedef FMOD_RESULT (*FMOD_DSP_GETPARAM_INT_CALLBACK)(void *dsp_state, int index, int *value, char *valuestr);
typedef FMOD_RESULT (*FMOD_DSP_GETPARAM_BOOL_CALLBACK)(void *dsp_state, int index, FMOD_BOOL *value, char *valuestr);
typedef FMOD_RESULT (*FMOD_DSP_GETPARAM_DATA_CALLBACK)(void *dsp_state, int index, void **data, unsigned int *length, char *valuestr);
typedef FMOD_BOOL   (*FMOD_DSP_SHOULDIPROCESS_CALLBACK)(void *dsp_state, FMOD_BOOL inputsidle, unsigned int length, FMOD_CHANNELMASK inmask, int inchannels, FMOD_SPEAKERMODE speakermode);
typedef FMOD_RESULT (*FMOD_DSP_SYSTEM_REGISTER_CALLBACK)(void *dsp_state);
typedef FMOD_RESULT (*FMOD_DSP_SYSTEM_DEREGISTER_CALLBACK)(void *dsp_state);
typedef FMOD_RESULT (*FMOD_DSP_SYSTEM_MIX_CALLBACK)(void *dsp_state, int stage);

/* ---- structs whose layout crosses the boundary ------------------------- */
typedef struct FMOD_ASYNCREADINFO {
    void *handle; unsigned int offset, sizebytes; int priority;
    void *userdata; void *buffer; unsigned int bytesread;
    FMOD_ASYNCREADINFO_DONE_CALLBACK done;
} FMOD_ASYNCREADINFO;

typedef struct FMOD_CREATESOUNDEXINFO {
    int cbsize; unsigned int length, fileoffset; int numchannels, defaultfrequency;
    FMOD_SOUND_FORMAT format; unsigned int decodebuffersize;
    int initialsubsound, numsubsounds; void *inclusionlist; int inclusionlistnum;
    FMOD_SOUND_PCMREADCALLBACK pcmreadcallback;
    FMOD_SOUND_PCMSETPOSCALLBACK pcmsetposcallback;
    FMOD_SOUND_NONBLOCKCALLBACK nonblockcallback;
    void *dlsname; void *encryptionkey; int maxpolyphony; void *userdata;
    FMOD_SOUND_TYPE suggestedsoundtype;
    FMOD_FILE_OPENCALLBACK fileuseropen; FMOD_FILE_CLOSECALLBACK fileuserclose;
    FMOD_FILE_READCALLBACK fileuserread; FMOD_FILE_SEEKCALLBACK fileuserseek;
    FMOD_FILE_ASYNCREADCALLBACK fileuserasyncread;
    FMOD_FILE_ASYNCCANCELCALLBACK fileuserasynccancel;
    void *fileuserdata; int filebuffersize;
    FMOD_CHANNELORDER channelorder; FMOD_CHANNELMASK channelmask;
    void *initialsoundgroup; unsigned int initialseekposition;
    FMOD_TIMEUNIT initialseekpostype; int ignoresetfilesystem;
    unsigned int audioqueuepolicy, minmidigranularity; int nonblockthreadid;
    void *fsbguid;
} FMOD_CREATESOUNDEXINFO;

typedef struct FMOD_ADVANCEDSETTINGS {
    int cbSize, maxMPEGCodecs, maxADPCMCodecs, maxXMACodecs, maxVorbisCodecs;
    int maxAT9Codecs, maxFADPCMCodecs, maxPCMCodecs, ASIONumChannels;
    void *ASIOChannelList; void *ASIOSpeakerList;
    float HRTFMinAngle, HRTFMaxAngle, HRTFFreq, vol0virtualvol;
    unsigned int defaultDecodeBufferSize;
    unsigned short profilePort;              /* 2-byte field: 2 bytes of padding follow */
    unsigned int geometryMaxFadeTime;
    float distanceFilterCenterFreq;
    int reverb3Dinstance, DSPBufferPoolSize;
    unsigned int stackSizeStream, stackSizeNonBlocking, stackSizeMixer;
    FMOD_DSP_RESAMPLER resamplerMethod;
    unsigned int commandQueueSize, randomSeed;
} FMOD_ADVANCEDSETTINGS;

typedef struct FMOD_REVERB_PROPERTIES {
    float DecayTime, EarlyDelay, LateDelay, HFReference, HFDecayRatio, Diffusion;
    float Density, LowShelfFrequency, LowShelfGain, HighCut, EarlyLateMix, WetLevel;
} FMOD_REVERB_PROPERTIES;

typedef struct FMOD_TAG {
    FMOD_TAGTYPE type; FMOD_TAGDATATYPE datatype; char *name; void *data;
    unsigned int datalen; FMOD_BOOL updated;
} FMOD_TAG;

typedef struct FMOD_DSP_METERING_INFO {
    int numsamples; float peaklevel[32]; float rmslevel[32]; short numchannels;
} FMOD_DSP_METERING_INFO;

/* DSP_DESCRIPTION is only ever passed in by the game (never out), and Celeste
 * never registers a DSP.  Declared for completeness of the ABI surface. */
typedef struct FMOD_DSP_DESCRIPTION {
    unsigned int pluginsdkversion; char name[32]; unsigned int version;
    int numinputbuffers, numoutputbuffers;
    FMOD_DSP_CREATECALLBACK create; FMOD_DSP_RELEASECALLBACK release;
    FMOD_DSP_RESETCALLBACK reset; FMOD_DSP_READCALLBACK read;
    FMOD_DSP_PROCESS_CALLBACK process; FMOD_DSP_SETPOSITIONCALLBACK setposition;
    int numparameters; void *paramdesc;
    FMOD_DSP_SETPARAM_FLOAT_CALLBACK setparameterfloat;
    FMOD_DSP_SETPARAM_INT_CALLBACK setparameterint;
    FMOD_DSP_SETPARAM_BOOL_CALLBACK setparameterbool;
    FMOD_DSP_SETPARAM_DATA_CALLBACK setparameterdata;
    FMOD_DSP_GETPARAM_FLOAT_CALLBACK getparameterfloat;
    FMOD_DSP_GETPARAM_INT_CALLBACK getparameterint;
    FMOD_DSP_GETPARAM_BOOL_CALLBACK getparameterbool;
    FMOD_DSP_GETPARAM_DATA_CALLBACK getparameterdata;
    FMOD_DSP_SHOULDIPROCESS_CALLBACK shouldiprocess; void *userdata;
    FMOD_DSP_SYSTEM_REGISTER_CALLBACK sys_register;
    FMOD_DSP_SYSTEM_DEREGISTER_CALLBACK sys_deregister;
    FMOD_DSP_SYSTEM_MIX_CALLBACK sys_mix;
} FMOD_DSP_DESCRIPTION;

/* ---- entry points ------------------------------------------------------ */
FMOD_RESULT FMOD_Channel_SetFrequency(FMOD_CHANNEL *channel, float frequency);
FMOD_RESULT FMOD_Channel_GetFrequency(FMOD_CHANNEL *channel, float *frequency);
FMOD_RESULT FMOD_Channel_SetPriority(FMOD_CHANNEL *channel, int priority);
FMOD_RESULT FMOD_Channel_GetPriority(FMOD_CHANNEL *channel, int *priority);
FMOD_RESULT FMOD_Channel_SetChannelGroup(FMOD_CHANNEL *channel, void *channelgroup);
FMOD_RESULT FMOD_Channel_GetChannelGroup(FMOD_CHANNEL *channel, void **channelgroup);
FMOD_RESULT FMOD_Channel_IsVirtual(FMOD_CHANNEL *channel, FMOD_BOOL *isvirtual);
FMOD_RESULT FMOD_Channel_GetCurrentSound(FMOD_CHANNEL *channel, void **sound);
FMOD_RESULT FMOD_Channel_GetIndex(FMOD_CHANNEL *channel, int *index);
FMOD_RESULT FMOD_Channel_SetPosition(FMOD_CHANNEL *channel, unsigned int position, FMOD_TIMEUNIT postype);
FMOD_RESULT FMOD_Channel_GetPosition(FMOD_CHANNEL *channel, unsigned int *position, FMOD_TIMEUNIT postype);
FMOD_RESULT FMOD_Channel_SetMode(FMOD_CHANNEL *channel, FMOD_MODE mode);
FMOD_RESULT FMOD_Channel_GetMode(FMOD_CHANNEL *channel, FMOD_MODE *mode);
FMOD_RESULT FMOD_Channel_SetLoopCount(FMOD_CHANNEL *channel, int loopcount);
FMOD_RESULT FMOD_Channel_GetLoopCount(FMOD_CHANNEL *channel, int *loopcount);
FMOD_RESULT FMOD_Channel_SetLoopPoints(FMOD_CHANNEL *channel, unsigned int loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int loopend, FMOD_TIMEUNIT loopendtype);
FMOD_RESULT FMOD_Channel_GetLoopPoints(FMOD_CHANNEL *channel, unsigned int *loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int *loopend, FMOD_TIMEUNIT loopendtype);
FMOD_RESULT FMOD_Channel_SetUserData(FMOD_CHANNEL *channel, void *userdata);
FMOD_RESULT FMOD_Channel_GetUserData(FMOD_CHANNEL *channel, void **userdata);
FMOD_RESULT FMOD_ChannelGroup_Stop(FMOD_CHANNELGROUP *channelgroup);
FMOD_RESULT FMOD_ChannelGroup_SetPaused(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL paused);
FMOD_RESULT FMOD_ChannelGroup_GetPaused(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL *paused);
FMOD_RESULT FMOD_ChannelGroup_GetVolume(FMOD_CHANNELGROUP *channelgroup, float *volume);
FMOD_RESULT FMOD_ChannelGroup_SetVolumeRamp(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL ramp);
FMOD_RESULT FMOD_ChannelGroup_GetVolumeRamp(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL *ramp);
FMOD_RESULT FMOD_ChannelGroup_GetAudibility(FMOD_CHANNELGROUP *channelgroup, float *audibility);
FMOD_RESULT FMOD_ChannelGroup_SetPitch(FMOD_CHANNELGROUP *channelgroup, float pitch);
FMOD_RESULT FMOD_ChannelGroup_GetPitch(FMOD_CHANNELGROUP *channelgroup, float *pitch);
FMOD_RESULT FMOD_ChannelGroup_SetMute(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL mute);
FMOD_RESULT FMOD_ChannelGroup_GetMute(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL *mute);
FMOD_RESULT FMOD_ChannelGroup_SetReverbProperties(FMOD_CHANNELGROUP *channelgroup, int instance, float wet);
FMOD_RESULT FMOD_ChannelGroup_GetReverbProperties(FMOD_CHANNELGROUP *channelgroup, int instance, float *wet);
FMOD_RESULT FMOD_ChannelGroup_SetLowPassGain(FMOD_CHANNELGROUP *channelgroup, float gain);
FMOD_RESULT FMOD_ChannelGroup_GetLowPassGain(FMOD_CHANNELGROUP *channelgroup, float *gain);
FMOD_RESULT FMOD_ChannelGroup_SetMode(FMOD_CHANNELGROUP *channelgroup, FMOD_MODE mode);
FMOD_RESULT FMOD_ChannelGroup_GetMode(FMOD_CHANNELGROUP *channelgroup, FMOD_MODE *mode);
FMOD_RESULT FMOD_ChannelGroup_SetCallback(FMOD_CHANNELGROUP *channelgroup, FMOD_CHANNEL_CALLBACK callback);
FMOD_RESULT FMOD_ChannelGroup_IsPlaying(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL *isplaying);
FMOD_RESULT FMOD_ChannelGroup_SetPan(FMOD_CHANNELGROUP *channelgroup, float pan);
FMOD_RESULT FMOD_ChannelGroup_SetMixLevelsOutput(FMOD_CHANNELGROUP *channelgroup, float frontleft, float frontright, float center, float lfe, float surroundleft, float surroundright, float backleft, float backright);
FMOD_RESULT FMOD_ChannelGroup_SetMixLevelsInput(FMOD_CHANNELGROUP *channelgroup, float *levels, int numlevels);
FMOD_RESULT FMOD_ChannelGroup_SetMixMatrix(FMOD_CHANNELGROUP *channelgroup, float *matrix, int outchannels, int inchannels, int inchannel_hop);
FMOD_RESULT FMOD_ChannelGroup_GetMixMatrix(FMOD_CHANNELGROUP *channelgroup, float *matrix, int *outchannels, int *inchannels, int inchannel_hop);
FMOD_RESULT FMOD_ChannelGroup_GetDSPClock(FMOD_CHANNELGROUP *channelgroup, unsigned long long *dspclock, unsigned long long *parentclock);
FMOD_RESULT FMOD_ChannelGroup_SetDelay(FMOD_CHANNELGROUP *channelgroup, unsigned long long dspclock_start, unsigned long long dspclock_end, FMOD_BOOL stopchannels);
FMOD_RESULT FMOD_ChannelGroup_GetDelay(FMOD_CHANNELGROUP *channelgroup, unsigned long long *dspclock_start, unsigned long long *dspclock_end, FMOD_BOOL *stopchannels);
FMOD_RESULT FMOD_ChannelGroup_AddFadePoint(FMOD_CHANNELGROUP *channelgroup, unsigned long long dspclock, float volume);
FMOD_RESULT FMOD_ChannelGroup_SetFadePointRamp(FMOD_CHANNELGROUP *channelgroup, unsigned long long dspclock, float volume);
FMOD_RESULT FMOD_ChannelGroup_RemoveFadePoints(FMOD_CHANNELGROUP *channelgroup, unsigned long long dspclock_start, unsigned long long dspclock_end);
FMOD_RESULT FMOD_ChannelGroup_GetFadePoints(FMOD_CHANNELGROUP *channelgroup, unsigned int *numpoints, unsigned long long *point_dspclock, float *point_volume);
FMOD_RESULT FMOD_ChannelGroup_Set3DAttributes(FMOD_CHANNELGROUP *channelgroup, const FMOD_VECTOR *pos, const FMOD_VECTOR *vel, const FMOD_VECTOR *alt_pan_pos);
FMOD_RESULT FMOD_ChannelGroup_Get3DAttributes(FMOD_CHANNELGROUP *channelgroup, FMOD_VECTOR *pos, FMOD_VECTOR *vel, FMOD_VECTOR *alt_pan_pos);
FMOD_RESULT FMOD_ChannelGroup_Set3DMinMaxDistance(FMOD_CHANNELGROUP *channelgroup, float mindistance, float maxdistance);
FMOD_RESULT FMOD_ChannelGroup_Get3DMinMaxDistance(FMOD_CHANNELGROUP *channelgroup, float *mindistance, float *maxdistance);
FMOD_RESULT FMOD_ChannelGroup_Set3DConeSettings(FMOD_CHANNELGROUP *channelgroup, float insideconeangle, float outsideconeangle, float outsidevolume);
FMOD_RESULT FMOD_ChannelGroup_Get3DConeSettings(FMOD_CHANNELGROUP *channelgroup, float *insideconeangle, float *outsideconeangle, float *outsidevolume);
FMOD_RESULT FMOD_ChannelGroup_Set3DConeOrientation(FMOD_CHANNELGROUP *channelgroup, const FMOD_VECTOR *orientation);
FMOD_RESULT FMOD_ChannelGroup_Get3DConeOrientation(FMOD_CHANNELGROUP *channelgroup, FMOD_VECTOR *orientation);
FMOD_RESULT FMOD_ChannelGroup_Set3DCustomRolloff(FMOD_CHANNELGROUP *channelgroup, const FMOD_VECTOR *points, int numpoints);
FMOD_RESULT FMOD_ChannelGroup_Get3DCustomRolloff(FMOD_CHANNELGROUP *channelgroup, void **points, int *numpoints);
FMOD_RESULT FMOD_ChannelGroup_Set3DOcclusion(FMOD_CHANNELGROUP *channelgroup, float directocclusion, float reverbocclusion);
FMOD_RESULT FMOD_ChannelGroup_Get3DOcclusion(FMOD_CHANNELGROUP *channelgroup, float *directocclusion, float *reverbocclusion);
FMOD_RESULT FMOD_ChannelGroup_Set3DSpread(FMOD_CHANNELGROUP *channelgroup, float angle);
FMOD_RESULT FMOD_ChannelGroup_Get3DSpread(FMOD_CHANNELGROUP *channelgroup, float *angle);
FMOD_RESULT FMOD_ChannelGroup_Set3DLevel(FMOD_CHANNELGROUP *channelgroup, float level);
FMOD_RESULT FMOD_ChannelGroup_Get3DLevel(FMOD_CHANNELGROUP *channelgroup, float *level);
FMOD_RESULT FMOD_ChannelGroup_Set3DDopplerLevel(FMOD_CHANNELGROUP *channelgroup, float level);
FMOD_RESULT FMOD_ChannelGroup_Get3DDopplerLevel(FMOD_CHANNELGROUP *channelgroup, float *level);
FMOD_RESULT FMOD_ChannelGroup_Set3DDistanceFilter(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL custom, float customLevel, float centerFreq);
FMOD_RESULT FMOD_ChannelGroup_Get3DDistanceFilter(FMOD_CHANNELGROUP *channelgroup, FMOD_BOOL *custom, float *customLevel, float *centerFreq);
FMOD_RESULT FMOD_ChannelGroup_GetSystemObject(FMOD_CHANNELGROUP *channelgroup, void **system);
FMOD_RESULT FMOD_ChannelGroup_SetVolume(FMOD_CHANNELGROUP *channelgroup, float volume);
FMOD_RESULT FMOD_ChannelGroup_GetDSP(FMOD_CHANNELGROUP *channelgroup, int index, void **dsp);
FMOD_RESULT FMOD_ChannelGroup_AddDSP(FMOD_CHANNELGROUP *channelgroup, int index, void *dsp);
FMOD_RESULT FMOD_ChannelGroup_RemoveDSP(FMOD_CHANNELGROUP *channelgroup, void *dsp);
FMOD_RESULT FMOD_ChannelGroup_GetNumDSPs(FMOD_CHANNELGROUP *channelgroup, int *numdsps);
FMOD_RESULT FMOD_ChannelGroup_SetDSPIndex(FMOD_CHANNELGROUP *channelgroup, void *dsp, int index);
FMOD_RESULT FMOD_ChannelGroup_GetDSPIndex(FMOD_CHANNELGROUP *channelgroup, void *dsp, int *index);
FMOD_RESULT FMOD_ChannelGroup_SetUserData(FMOD_CHANNELGROUP *channelgroup, void *userdata);
FMOD_RESULT FMOD_ChannelGroup_GetUserData(FMOD_CHANNELGROUP *channelgroup, void **userdata);
FMOD_RESULT FMOD_ChannelGroup_Release(FMOD_CHANNELGROUP *channelgroup);
FMOD_RESULT FMOD_ChannelGroup_AddGroup(FMOD_CHANNELGROUP *channelgroup, void *group, FMOD_BOOL propagatedspclock, void **connection);
FMOD_RESULT FMOD_ChannelGroup_GetNumGroups(FMOD_CHANNELGROUP *channelgroup, int *numgroups);
FMOD_RESULT FMOD_ChannelGroup_GetGroup(FMOD_CHANNELGROUP *channelgroup, int index, void **group);
FMOD_RESULT FMOD_ChannelGroup_GetParentGroup(FMOD_CHANNELGROUP *channelgroup, void **group);
FMOD_RESULT FMOD_ChannelGroup_GetName(FMOD_CHANNELGROUP *channelgroup, void *name, int namelen);
FMOD_RESULT FMOD_ChannelGroup_GetNumChannels(FMOD_CHANNELGROUP *channelgroup, int *numchannels);
FMOD_RESULT FMOD_ChannelGroup_GetChannel(FMOD_CHANNELGROUP *channelgroup, int index, void **channel);
FMOD_RESULT FMOD_DSP_Release(FMOD_DSP *dsp);
FMOD_RESULT FMOD_DSP_GetSystemObject(FMOD_DSP *dsp, void **system);
FMOD_RESULT FMOD_DSP_AddInput(FMOD_DSP *dsp, void *target, void **connection, FMOD_DSPCONNECTION_TYPE type);
FMOD_RESULT FMOD_DSP_DisconnectFrom(FMOD_DSP *dsp, void *target, void *connection);
FMOD_RESULT FMOD_DSP_DisconnectAll(FMOD_DSP *dsp, FMOD_BOOL inputs, FMOD_BOOL outputs);
FMOD_RESULT FMOD_DSP_GetNumInputs(FMOD_DSP *dsp, int *numinputs);
FMOD_RESULT FMOD_DSP_GetNumOutputs(FMOD_DSP *dsp, int *numoutputs);
FMOD_RESULT FMOD_DSP_GetInput(FMOD_DSP *dsp, int index, void **input, void **inputconnection);
FMOD_RESULT FMOD_DSP_GetOutput(FMOD_DSP *dsp, int index, void **output, void **outputconnection);
FMOD_RESULT FMOD_DSP_SetActive(FMOD_DSP *dsp, FMOD_BOOL active);
FMOD_RESULT FMOD_DSP_GetActive(FMOD_DSP *dsp, FMOD_BOOL *active);
FMOD_RESULT FMOD_DSP_SetBypass(FMOD_DSP *dsp, FMOD_BOOL bypass);
FMOD_RESULT FMOD_DSP_GetBypass(FMOD_DSP *dsp, FMOD_BOOL *bypass);
FMOD_RESULT FMOD_DSP_SetWetDryMix(FMOD_DSP *dsp, float prewet, float postwet, float dry);
FMOD_RESULT FMOD_DSP_GetWetDryMix(FMOD_DSP *dsp, float *prewet, float *postwet, float *dry);
FMOD_RESULT FMOD_DSP_SetChannelFormat(FMOD_DSP *dsp, FMOD_CHANNELMASK channelmask, int numchannels, FMOD_SPEAKERMODE source_speakermode);
FMOD_RESULT FMOD_DSP_GetChannelFormat(FMOD_DSP *dsp, FMOD_CHANNELMASK *channelmask, int *numchannels, FMOD_SPEAKERMODE *source_speakermode);
FMOD_RESULT FMOD_DSP_GetOutputChannelFormat(FMOD_DSP *dsp, FMOD_CHANNELMASK inmask, int inchannels, FMOD_SPEAKERMODE inspeakermode, FMOD_CHANNELMASK *outmask, int *outchannels, FMOD_SPEAKERMODE *outspeakermode);
FMOD_RESULT FMOD_DSP_Reset(FMOD_DSP *dsp);
FMOD_RESULT FMOD_DSP_SetParameterFloat(FMOD_DSP *dsp, int index, float value);
FMOD_RESULT FMOD_DSP_SetParameterInt(FMOD_DSP *dsp, int index, int value);
FMOD_RESULT FMOD_DSP_SetParameterBool(FMOD_DSP *dsp, int index, FMOD_BOOL value);
FMOD_RESULT FMOD_DSP_SetParameterData(FMOD_DSP *dsp, int index, void *data, unsigned int length);
FMOD_RESULT FMOD_DSP_GetParameterFloat(FMOD_DSP *dsp, int index, float *value, void *valuestr, int valuestrlen);
FMOD_RESULT FMOD_DSP_GetParameterInt(FMOD_DSP *dsp, int index, int *value, void *valuestr, int valuestrlen);
FMOD_RESULT FMOD_DSP_GetParameterBool(FMOD_DSP *dsp, int index, FMOD_BOOL *value, void *valuestr, int valuestrlen);
FMOD_RESULT FMOD_DSP_GetParameterData(FMOD_DSP *dsp, int index, void **data, unsigned int *length, void *valuestr, int valuestrlen);
FMOD_RESULT FMOD_DSP_GetNumParameters(FMOD_DSP *dsp, int *numparams);
FMOD_RESULT FMOD_DSP_GetParameterInfo(FMOD_DSP *dsp, int index, void **desc);
FMOD_RESULT FMOD_DSP_GetDataParameterIndex(FMOD_DSP *dsp, int datatype, int *index);
FMOD_RESULT FMOD_DSP_ShowConfigDialog(FMOD_DSP *dsp, void *hwnd, FMOD_BOOL show);
FMOD_RESULT FMOD_DSP_GetInfo(FMOD_DSP *dsp, void *name, unsigned int *version, int *channels, int *configwidth, int *configheight);
FMOD_RESULT FMOD_DSP_GetType(FMOD_DSP *dsp, FMOD_DSP_TYPE *type);
FMOD_RESULT FMOD_DSP_GetIdle(FMOD_DSP *dsp, FMOD_BOOL *idle);
FMOD_RESULT FMOD_DSP_SetUserData(FMOD_DSP *dsp, void *userdata);
FMOD_RESULT FMOD_DSP_GetUserData(FMOD_DSP *dsp, void **userdata);
FMOD_RESULT FMOD_DSP_SetMeteringEnabled(FMOD_DSP *dsp, FMOD_BOOL inputEnabled, FMOD_BOOL outputEnabled);
FMOD_RESULT FMOD_DSP_GetMeteringEnabled(FMOD_DSP *dsp, FMOD_BOOL *inputEnabled, FMOD_BOOL *outputEnabled);
FMOD_RESULT FMOD_DSP_GetMeteringInfo(FMOD_DSP *dsp, FMOD_DSP_METERING_INFO *inputInfo, FMOD_DSP_METERING_INFO *outputInfo);
FMOD_RESULT FMOD_DSP_GetCPUUsage(FMOD_DSP *dsp, unsigned int *exclusive, unsigned int *inclusive);
FMOD_RESULT FMOD_DSPConnection_GetInput(FMOD_DSPCONNECTION *dspconnection, void **input);
FMOD_RESULT FMOD_DSPConnection_GetOutput(FMOD_DSPCONNECTION *dspconnection, void **output);
FMOD_RESULT FMOD_DSPConnection_SetMix(FMOD_DSPCONNECTION *dspconnection, float volume);
FMOD_RESULT FMOD_DSPConnection_GetMix(FMOD_DSPCONNECTION *dspconnection, float *volume);
FMOD_RESULT FMOD_DSPConnection_SetMixMatrix(FMOD_DSPCONNECTION *dspconnection, float *matrix, int outchannels, int inchannels, int inchannel_hop);
FMOD_RESULT FMOD_DSPConnection_GetMixMatrix(FMOD_DSPCONNECTION *dspconnection, float *matrix, int *outchannels, int *inchannels, int inchannel_hop);
FMOD_RESULT FMOD_DSPConnection_GetType(FMOD_DSPCONNECTION *dspconnection, FMOD_DSPCONNECTION_TYPE *type);
FMOD_RESULT FMOD_DSPConnection_SetUserData(FMOD_DSPCONNECTION *dspconnection, void *userdata);
FMOD_RESULT FMOD_DSPConnection_GetUserData(FMOD_DSPCONNECTION *dspconnection, void **userdata);
FMOD_RESULT FMOD_Debug_Initialize(FMOD_DEBUG_FLAGS flags, FMOD_DEBUG_MODE mode, FMOD_DEBUG_CALLBACK callback, const char *filename);
FMOD_RESULT FMOD_System_Create(void **system);
FMOD_RESULT FMOD_Geometry_Release(FMOD_GEOMETRY *geometry);
FMOD_RESULT FMOD_Geometry_AddPolygon(FMOD_GEOMETRY *geometry, float directocclusion, float reverbocclusion, FMOD_BOOL doublesided, int numvertices, FMOD_VECTOR *vertices, int *polygonindex);
FMOD_RESULT FMOD_Geometry_GetNumPolygons(FMOD_GEOMETRY *geometry, int *numpolygons);
FMOD_RESULT FMOD_Geometry_GetMaxPolygons(FMOD_GEOMETRY *geometry, int *maxpolygons, int *maxvertices);
FMOD_RESULT FMOD_Geometry_GetPolygonNumVertices(FMOD_GEOMETRY *geometry, int index, int *numvertices);
FMOD_RESULT FMOD_Geometry_SetPolygonVertex(FMOD_GEOMETRY *geometry, int index, int vertexindex, const FMOD_VECTOR *vertex);
FMOD_RESULT FMOD_Geometry_GetPolygonVertex(FMOD_GEOMETRY *geometry, int index, int vertexindex, FMOD_VECTOR *vertex);
FMOD_RESULT FMOD_Geometry_SetPolygonAttributes(FMOD_GEOMETRY *geometry, int index, float directocclusion, float reverbocclusion, FMOD_BOOL doublesided);
FMOD_RESULT FMOD_Geometry_GetPolygonAttributes(FMOD_GEOMETRY *geometry, int index, float *directocclusion, float *reverbocclusion, FMOD_BOOL *doublesided);
FMOD_RESULT FMOD_Geometry_SetActive(FMOD_GEOMETRY *geometry, FMOD_BOOL active);
FMOD_RESULT FMOD_Geometry_GetActive(FMOD_GEOMETRY *geometry, FMOD_BOOL *active);
FMOD_RESULT FMOD_Geometry_SetRotation(FMOD_GEOMETRY *geometry, const FMOD_VECTOR *forward, const FMOD_VECTOR *up);
FMOD_RESULT FMOD_Geometry_GetRotation(FMOD_GEOMETRY *geometry, FMOD_VECTOR *forward, FMOD_VECTOR *up);
FMOD_RESULT FMOD_Geometry_SetPosition(FMOD_GEOMETRY *geometry, const FMOD_VECTOR *position);
FMOD_RESULT FMOD_Geometry_GetPosition(FMOD_GEOMETRY *geometry, FMOD_VECTOR *position);
FMOD_RESULT FMOD_Geometry_SetScale(FMOD_GEOMETRY *geometry, const FMOD_VECTOR *scale);
FMOD_RESULT FMOD_Geometry_GetScale(FMOD_GEOMETRY *geometry, FMOD_VECTOR *scale);
FMOD_RESULT FMOD_Geometry_Save(FMOD_GEOMETRY *geometry, void *data, int *datasize);
FMOD_RESULT FMOD_Geometry_SetUserData(FMOD_GEOMETRY *geometry, void *userdata);
FMOD_RESULT FMOD_Geometry_GetUserData(FMOD_GEOMETRY *geometry, void **userdata);
FMOD_RESULT FMOD_Memory_Initialize(void *poolmem, int poollen, FMOD_MEMORY_ALLOC_CALLBACK useralloc, FMOD_MEMORY_REALLOC_CALLBACK userrealloc, FMOD_MEMORY_FREE_CALLBACK userfree, FMOD_MEMORY_TYPE memtypeflags);
FMOD_RESULT FMOD_Memory_GetStats(int *currentalloced, int *maxalloced, FMOD_BOOL blocking);
FMOD_RESULT FMOD_Reverb3D_Release(FMOD_REVERB3D *reverb);
FMOD_RESULT FMOD_Reverb3D_Set3DAttributes(FMOD_REVERB3D *reverb, const FMOD_VECTOR *position, float mindistance, float maxdistance);
FMOD_RESULT FMOD_Reverb3D_Get3DAttributes(FMOD_REVERB3D *reverb, const FMOD_VECTOR *position, float *mindistance, float *maxdistance);
FMOD_RESULT FMOD_Reverb3D_SetProperties(FMOD_REVERB3D *reverb, FMOD_REVERB_PROPERTIES *properties);
FMOD_RESULT FMOD_Reverb3D_GetProperties(FMOD_REVERB3D *reverb, FMOD_REVERB_PROPERTIES *properties);
FMOD_RESULT FMOD_Reverb3D_SetActive(FMOD_REVERB3D *reverb, FMOD_BOOL active);
FMOD_RESULT FMOD_Reverb3D_GetActive(FMOD_REVERB3D *reverb, FMOD_BOOL *active);
FMOD_RESULT FMOD_Reverb3D_SetUserData(FMOD_REVERB3D *reverb, void *userdata);
FMOD_RESULT FMOD_Reverb3D_GetUserData(FMOD_REVERB3D *reverb, void **userdata);
FMOD_RESULT FMOD_Sound_Release(FMOD_SOUND *sound);
FMOD_RESULT FMOD_Sound_GetSystemObject(FMOD_SOUND *sound, void **system);
FMOD_RESULT FMOD_Sound_Lock(FMOD_SOUND *sound, unsigned int offset, unsigned int length, void **ptr1, void **ptr2, unsigned int *len1, unsigned int *len2);
FMOD_RESULT FMOD_Sound_Unlock(FMOD_SOUND *sound, void *ptr1, void *ptr2, unsigned int len1, unsigned int len2);
FMOD_RESULT FMOD_Sound_SetDefaults(FMOD_SOUND *sound, float frequency, int priority);
FMOD_RESULT FMOD_Sound_GetDefaults(FMOD_SOUND *sound, float *frequency, int *priority);
FMOD_RESULT FMOD_Sound_Set3DMinMaxDistance(FMOD_SOUND *sound, float min, float max);
FMOD_RESULT FMOD_Sound_Get3DMinMaxDistance(FMOD_SOUND *sound, float *min, float *max);
FMOD_RESULT FMOD_Sound_Set3DConeSettings(FMOD_SOUND *sound, float insideconeangle, float outsideconeangle, float outsidevolume);
FMOD_RESULT FMOD_Sound_Get3DConeSettings(FMOD_SOUND *sound, float *insideconeangle, float *outsideconeangle, float *outsidevolume);
FMOD_RESULT FMOD_Sound_Set3DCustomRolloff(FMOD_SOUND *sound, const FMOD_VECTOR *points, int numpoints);
FMOD_RESULT FMOD_Sound_Get3DCustomRolloff(FMOD_SOUND *sound, void **points, int *numpoints);
FMOD_RESULT FMOD_Sound_GetSubSound(FMOD_SOUND *sound, int index, void **subsound);
FMOD_RESULT FMOD_Sound_GetSubSoundParent(FMOD_SOUND *sound, void **parentsound);
FMOD_RESULT FMOD_Sound_GetName(FMOD_SOUND *sound, void *name, int namelen);
FMOD_RESULT FMOD_Sound_GetLength(FMOD_SOUND *sound, unsigned int *length, FMOD_TIMEUNIT lengthtype);
FMOD_RESULT FMOD_Sound_GetFormat(FMOD_SOUND *sound, FMOD_SOUND_TYPE *type, FMOD_SOUND_FORMAT *format, int *channels, int *bits);
FMOD_RESULT FMOD_Sound_GetNumSubSounds(FMOD_SOUND *sound, int *numsubsounds);
FMOD_RESULT FMOD_Sound_GetNumTags(FMOD_SOUND *sound, int *numtags, int *numtagsupdated);
FMOD_RESULT FMOD_Sound_GetTag(FMOD_SOUND *sound, const char *name, int index, FMOD_TAG *tag);
FMOD_RESULT FMOD_Sound_GetOpenState(FMOD_SOUND *sound, FMOD_OPENSTATE *openstate, unsigned int *percentbuffered, FMOD_BOOL *starving, FMOD_BOOL *diskbusy);
FMOD_RESULT FMOD_Sound_ReadData(FMOD_SOUND *sound, void *buffer, unsigned int length, unsigned int *read);
FMOD_RESULT FMOD_Sound_SeekData(FMOD_SOUND *sound, unsigned int pcm);
FMOD_RESULT FMOD_Sound_SetSoundGroup(FMOD_SOUND *sound, void *soundgroup);
FMOD_RESULT FMOD_Sound_GetSoundGroup(FMOD_SOUND *sound, void **soundgroup);
FMOD_RESULT FMOD_Sound_GetNumSyncPoints(FMOD_SOUND *sound, int *numsyncpoints);
FMOD_RESULT FMOD_Sound_GetSyncPoint(FMOD_SOUND *sound, int index, void **point);
FMOD_RESULT FMOD_Sound_GetSyncPointInfo(FMOD_SOUND *sound, void *point, void *name, int namelen, unsigned int *offset, FMOD_TIMEUNIT offsettype);
FMOD_RESULT FMOD_Sound_AddSyncPoint(FMOD_SOUND *sound, unsigned int offset, FMOD_TIMEUNIT offsettype, const char *name, void **point);
FMOD_RESULT FMOD_Sound_DeleteSyncPoint(FMOD_SOUND *sound, void *point);
FMOD_RESULT FMOD_Sound_SetMode(FMOD_SOUND *sound, FMOD_MODE mode);
FMOD_RESULT FMOD_Sound_GetMode(FMOD_SOUND *sound, FMOD_MODE *mode);
FMOD_RESULT FMOD_Sound_SetLoopCount(FMOD_SOUND *sound, int loopcount);
FMOD_RESULT FMOD_Sound_GetLoopCount(FMOD_SOUND *sound, int *loopcount);
FMOD_RESULT FMOD_Sound_SetLoopPoints(FMOD_SOUND *sound, unsigned int loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int loopend, FMOD_TIMEUNIT loopendtype);
FMOD_RESULT FMOD_Sound_GetLoopPoints(FMOD_SOUND *sound, unsigned int *loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int *loopend, FMOD_TIMEUNIT loopendtype);
FMOD_RESULT FMOD_Sound_GetMusicNumChannels(FMOD_SOUND *sound, int *numchannels);
FMOD_RESULT FMOD_Sound_SetMusicChannelVolume(FMOD_SOUND *sound, int channel, float volume);
FMOD_RESULT FMOD_Sound_GetMusicChannelVolume(FMOD_SOUND *sound, int channel, float *volume);
FMOD_RESULT FMOD_Sound_SetMusicSpeed(FMOD_SOUND *sound, float speed);
FMOD_RESULT FMOD_Sound_GetMusicSpeed(FMOD_SOUND *sound, float *speed);
FMOD_RESULT FMOD_Sound_SetUserData(FMOD_SOUND *sound, void *userdata);
FMOD_RESULT FMOD_Sound_GetUserData(FMOD_SOUND *sound, void **userdata);
FMOD_RESULT FMOD_SoundGroup_Release(FMOD_SOUNDGROUP *soundgroup);
FMOD_RESULT FMOD_SoundGroup_GetSystemObject(FMOD_SOUNDGROUP *soundgroup, void **system);
FMOD_RESULT FMOD_SoundGroup_SetMaxAudible(FMOD_SOUNDGROUP *soundgroup, int maxaudible);
FMOD_RESULT FMOD_SoundGroup_GetMaxAudible(FMOD_SOUNDGROUP *soundgroup, int *maxaudible);
FMOD_RESULT FMOD_SoundGroup_SetMaxAudibleBehavior(FMOD_SOUNDGROUP *soundgroup, FMOD_SOUNDGROUP_BEHAVIOR behavior);
FMOD_RESULT FMOD_SoundGroup_GetMaxAudibleBehavior(FMOD_SOUNDGROUP *soundgroup, FMOD_SOUNDGROUP_BEHAVIOR *behavior);
FMOD_RESULT FMOD_SoundGroup_SetMuteFadeSpeed(FMOD_SOUNDGROUP *soundgroup, float speed);
FMOD_RESULT FMOD_SoundGroup_GetMuteFadeSpeed(FMOD_SOUNDGROUP *soundgroup, float *speed);
FMOD_RESULT FMOD_SoundGroup_SetVolume(FMOD_SOUNDGROUP *soundgroup, float volume);
FMOD_RESULT FMOD_SoundGroup_GetVolume(FMOD_SOUNDGROUP *soundgroup, float *volume);
FMOD_RESULT FMOD_SoundGroup_Stop(FMOD_SOUNDGROUP *soundgroup);
FMOD_RESULT FMOD_SoundGroup_GetName(FMOD_SOUNDGROUP *soundgroup, void *name, int namelen);
FMOD_RESULT FMOD_SoundGroup_GetNumSounds(FMOD_SOUNDGROUP *soundgroup, int *numsounds);
FMOD_RESULT FMOD_SoundGroup_GetSound(FMOD_SOUNDGROUP *soundgroup, int index, void **sound);
FMOD_RESULT FMOD_SoundGroup_GetNumPlaying(FMOD_SOUNDGROUP *soundgroup, int *numplaying);
FMOD_RESULT FMOD_SoundGroup_SetUserData(FMOD_SOUNDGROUP *soundgroup, void *userdata);
FMOD_RESULT FMOD_SoundGroup_GetUserData(FMOD_SOUNDGROUP *soundgroup, void **userdata);
FMOD_RESULT FMOD_System_Release(FMOD_SYSTEM *system);
FMOD_RESULT FMOD_System_SetOutput(FMOD_SYSTEM *system, FMOD_OUTPUTTYPE output);
FMOD_RESULT FMOD_System_GetOutput(FMOD_SYSTEM *system, FMOD_OUTPUTTYPE *output);
FMOD_RESULT FMOD_System_GetNumDrivers(FMOD_SYSTEM *system, int *numdrivers);
FMOD_RESULT FMOD_System_GetDriverInfo(FMOD_SYSTEM *system, int id, void *name, int namelen, FMOD_GUID *guid, int *systemrate, FMOD_SPEAKERMODE *speakermode, int *speakermodechannels);
FMOD_RESULT FMOD_System_SetDriver(FMOD_SYSTEM *system, int driver);
FMOD_RESULT FMOD_System_GetDriver(FMOD_SYSTEM *system, int *driver);
FMOD_RESULT FMOD_System_SetSoftwareChannels(FMOD_SYSTEM *system, int numsoftwarechannels);
FMOD_RESULT FMOD_System_GetSoftwareChannels(FMOD_SYSTEM *system, int *numsoftwarechannels);
FMOD_RESULT FMOD_System_SetSoftwareFormat(FMOD_SYSTEM *system, int samplerate, FMOD_SPEAKERMODE speakermode, int numrawspeakers);
FMOD_RESULT FMOD_System_GetSoftwareFormat(FMOD_SYSTEM *system, int *samplerate, FMOD_SPEAKERMODE *speakermode, int *numrawspeakers);
FMOD_RESULT FMOD_System_SetDSPBufferSize(FMOD_SYSTEM *system, unsigned int bufferlength, int numbuffers);
FMOD_RESULT FMOD_System_GetDSPBufferSize(FMOD_SYSTEM *system, unsigned int *bufferlength, int *numbuffers);
FMOD_RESULT FMOD_System_SetFileSystem(FMOD_SYSTEM *system, FMOD_FILE_OPENCALLBACK useropen, FMOD_FILE_CLOSECALLBACK userclose, FMOD_FILE_READCALLBACK userread, FMOD_FILE_SEEKCALLBACK userseek, FMOD_FILE_ASYNCREADCALLBACK userasyncread, FMOD_FILE_ASYNCCANCELCALLBACK userasynccancel, int blockalign);
FMOD_RESULT FMOD_System_AttachFileSystem(FMOD_SYSTEM *system, FMOD_FILE_OPENCALLBACK useropen, FMOD_FILE_CLOSECALLBACK userclose, FMOD_FILE_READCALLBACK userread, FMOD_FILE_SEEKCALLBACK userseek);
FMOD_RESULT FMOD_System_SetPluginPath(FMOD_SYSTEM *system, const char *path);
FMOD_RESULT FMOD_System_LoadPlugin(FMOD_SYSTEM *system, const char *filename, unsigned int *handle, unsigned int priority);
FMOD_RESULT FMOD_System_UnloadPlugin(FMOD_SYSTEM *system, unsigned int handle);
FMOD_RESULT FMOD_System_GetNumNestedPlugins(FMOD_SYSTEM *system, unsigned int handle, int *count);
FMOD_RESULT FMOD_System_GetNestedPlugin(FMOD_SYSTEM *system, unsigned int handle, int index, unsigned int *nestedhandle);
FMOD_RESULT FMOD_System_GetNumPlugins(FMOD_SYSTEM *system, FMOD_PLUGINTYPE plugintype, int *numplugins);
FMOD_RESULT FMOD_System_GetPluginHandle(FMOD_SYSTEM *system, FMOD_PLUGINTYPE plugintype, int index, unsigned int *handle);
FMOD_RESULT FMOD_System_GetPluginInfo(FMOD_SYSTEM *system, unsigned int handle, FMOD_PLUGINTYPE *plugintype, void *name, int namelen, unsigned int *version);
FMOD_RESULT FMOD_System_CreateDSPByPlugin(FMOD_SYSTEM *system, unsigned int handle, void **dsp);
FMOD_RESULT FMOD_System_SetOutputByPlugin(FMOD_SYSTEM *system, unsigned int handle);
FMOD_RESULT FMOD_System_GetOutputByPlugin(FMOD_SYSTEM *system, unsigned int *handle);
FMOD_RESULT FMOD_System_GetDSPInfoByPlugin(FMOD_SYSTEM *system, unsigned int handle, void **description);
FMOD_RESULT FMOD_System_RegisterDSP(FMOD_SYSTEM *system, FMOD_DSP_DESCRIPTION *description, unsigned int *handle);
FMOD_RESULT FMOD_System_Init(FMOD_SYSTEM *system, int maxchannels, FMOD_INITFLAGS flags, void *extradriverdata);
FMOD_RESULT FMOD_System_Close(FMOD_SYSTEM *system);
FMOD_RESULT FMOD_System_Update(FMOD_SYSTEM *system);
FMOD_RESULT FMOD_System_SetAdvancedSettings(FMOD_SYSTEM *system, FMOD_ADVANCEDSETTINGS *settings);
FMOD_RESULT FMOD_System_GetAdvancedSettings(FMOD_SYSTEM *system, FMOD_ADVANCEDSETTINGS *settings);
FMOD_RESULT FMOD_System_Set3DRolloffCallback(FMOD_SYSTEM *system, FMOD_CB_3D_ROLLOFFCALLBACK callback);
FMOD_RESULT FMOD_System_MixerSuspend(FMOD_SYSTEM *system);
FMOD_RESULT FMOD_System_MixerResume(FMOD_SYSTEM *system);
FMOD_RESULT FMOD_System_GetDefaultMixMatrix(FMOD_SYSTEM *system, FMOD_SPEAKERMODE sourcespeakermode, FMOD_SPEAKERMODE targetspeakermode, float *matrix, int matrixhop);
FMOD_RESULT FMOD_System_GetSpeakerModeChannels(FMOD_SYSTEM *system, FMOD_SPEAKERMODE mode, int *channels);
FMOD_RESULT FMOD_System_SetCallback(FMOD_SYSTEM *system, FMOD_SYSTEM_CALLBACK callback, FMOD_SYSTEM_CALLBACK_TYPE callbackmask);
FMOD_RESULT FMOD_System_SetSpeakerPosition(FMOD_SYSTEM *system, FMOD_SPEAKER speaker, float x, float y, FMOD_BOOL active);
FMOD_RESULT FMOD_System_GetSpeakerPosition(FMOD_SYSTEM *system, FMOD_SPEAKER speaker, float *x, float *y, FMOD_BOOL *active);
FMOD_RESULT FMOD_System_Set3DSettings(FMOD_SYSTEM *system, float dopplerscale, float distancefactor, float rolloffscale);
FMOD_RESULT FMOD_System_Get3DSettings(FMOD_SYSTEM *system, float *dopplerscale, float *distancefactor, float *rolloffscale);
FMOD_RESULT FMOD_System_Set3DNumListeners(FMOD_SYSTEM *system, int numlisteners);
FMOD_RESULT FMOD_System_Get3DNumListeners(FMOD_SYSTEM *system, int *numlisteners);
FMOD_RESULT FMOD_System_Set3DListenerAttributes(FMOD_SYSTEM *system, int listener, const FMOD_VECTOR *pos, const FMOD_VECTOR *vel, const FMOD_VECTOR *forward, const FMOD_VECTOR *up);
FMOD_RESULT FMOD_System_Get3DListenerAttributes(FMOD_SYSTEM *system, int listener, FMOD_VECTOR *pos, FMOD_VECTOR *vel, FMOD_VECTOR *forward, FMOD_VECTOR *up);
FMOD_RESULT FMOD_System_SetStreamBufferSize(FMOD_SYSTEM *system, unsigned int filebuffersize, FMOD_TIMEUNIT filebuffersizetype);
FMOD_RESULT FMOD_System_GetStreamBufferSize(FMOD_SYSTEM *system, unsigned int *filebuffersize, FMOD_TIMEUNIT *filebuffersizetype);
FMOD_RESULT FMOD_System_GetVersion(FMOD_SYSTEM *system, unsigned int *version);
FMOD_RESULT FMOD_System_GetOutputHandle(FMOD_SYSTEM *system, void **handle);
FMOD_RESULT FMOD_System_GetChannelsPlaying(FMOD_SYSTEM *system, int *channels, int *realchannels);
FMOD_RESULT FMOD_System_GetCPUUsage(FMOD_SYSTEM *system, float *dsp, float *stream, float *geometry, float *update, float *total);
FMOD_RESULT FMOD_System_GetFileUsage(FMOD_SYSTEM *system, long long *sampleBytesRead, long long *streamBytesRead, long long *otherBytesRead);
FMOD_RESULT FMOD_System_GetSoundRAM(FMOD_SYSTEM *system, int *currentalloced, int *maxalloced, int *total);
FMOD_RESULT FMOD_System_CreateSound(FMOD_SYSTEM *system, const char *name_or_data, FMOD_MODE mode, FMOD_CREATESOUNDEXINFO *exinfo, void **sound);
FMOD_RESULT FMOD_System_CreateStream(FMOD_SYSTEM *system, const char *name_or_data, FMOD_MODE mode, FMOD_CREATESOUNDEXINFO *exinfo, void **sound);
FMOD_RESULT FMOD_System_CreateDSP(FMOD_SYSTEM *system, FMOD_DSP_DESCRIPTION *description, void **dsp);
FMOD_RESULT FMOD_System_CreateDSPByType(FMOD_SYSTEM *system, FMOD_DSP_TYPE type, void **dsp);
FMOD_RESULT FMOD_System_CreateChannelGroup(FMOD_SYSTEM *system, const char *name, void **channelgroup);
FMOD_RESULT FMOD_System_CreateSoundGroup(FMOD_SYSTEM *system, const char *name, void **soundgroup);
FMOD_RESULT FMOD_System_CreateReverb3D(FMOD_SYSTEM *system, void **reverb);
FMOD_RESULT FMOD_System_PlaySound(FMOD_SYSTEM *system, void *sound, void *channelGroup, FMOD_BOOL paused, void **channel);
FMOD_RESULT FMOD_System_PlayDSP(FMOD_SYSTEM *system, void *dsp, void *channelGroup, FMOD_BOOL paused, void **channel);
FMOD_RESULT FMOD_System_GetChannel(FMOD_SYSTEM *system, int channelid, void **channel);
FMOD_RESULT FMOD_System_GetMasterChannelGroup(FMOD_SYSTEM *system, void **channelgroup);
FMOD_RESULT FMOD_System_GetMasterSoundGroup(FMOD_SYSTEM *system, void **soundgroup);
FMOD_RESULT FMOD_System_AttachChannelGroupToPort(FMOD_SYSTEM *system, unsigned int portType, unsigned long long portIndex, void *channelgroup, FMOD_BOOL passThru);
FMOD_RESULT FMOD_System_DetachChannelGroupFromPort(FMOD_SYSTEM *system, void *channelgroup);
FMOD_RESULT FMOD_System_SetReverbProperties(FMOD_SYSTEM *system, int instance, FMOD_REVERB_PROPERTIES *prop);
FMOD_RESULT FMOD_System_GetReverbProperties(FMOD_SYSTEM *system, int instance, FMOD_REVERB_PROPERTIES *prop);
FMOD_RESULT FMOD_System_LockDSP(FMOD_SYSTEM *system);
FMOD_RESULT FMOD_System_UnlockDSP(FMOD_SYSTEM *system);
FMOD_RESULT FMOD_System_GetRecordNumDrivers(FMOD_SYSTEM *system, int *numdrivers, int *numconnected);
FMOD_RESULT FMOD_System_GetRecordDriverInfo(FMOD_SYSTEM *system, int id, void *name, int namelen, FMOD_GUID *guid, int *systemrate, FMOD_SPEAKERMODE *speakermode, int *speakermodechannels, FMOD_DRIVER_STATE *state);
FMOD_RESULT FMOD_System_GetRecordPosition(FMOD_SYSTEM *system, int id, unsigned int *position);
FMOD_RESULT FMOD_System_RecordStart(FMOD_SYSTEM *system, int id, void *sound, FMOD_BOOL loop);
FMOD_RESULT FMOD_System_RecordStop(FMOD_SYSTEM *system, int id);
FMOD_RESULT FMOD_System_IsRecording(FMOD_SYSTEM *system, int id, FMOD_BOOL *recording);
FMOD_RESULT FMOD_System_CreateGeometry(FMOD_SYSTEM *system, int maxpolygons, int maxvertices, void **geometry);
FMOD_RESULT FMOD_System_SetGeometrySettings(FMOD_SYSTEM *system, float maxworldsize);
FMOD_RESULT FMOD_System_GetGeometrySettings(FMOD_SYSTEM *system, float *maxworldsize);
FMOD_RESULT FMOD_System_LoadGeometry(FMOD_SYSTEM *system, void *data, int datasize, void **geometry);
FMOD_RESULT FMOD_System_GetGeometryOcclusion(FMOD_SYSTEM *system, const FMOD_VECTOR *listener, const FMOD_VECTOR *source, float *direct, float *reverb);
FMOD_RESULT FMOD_System_SetNetworkProxy(FMOD_SYSTEM *system, const char *proxy);
FMOD_RESULT FMOD_System_GetNetworkProxy(FMOD_SYSTEM *system, void *proxy, int proxylen);
FMOD_RESULT FMOD_System_SetNetworkTimeout(FMOD_SYSTEM *system, int timeout);
FMOD_RESULT FMOD_System_GetNetworkTimeout(FMOD_SYSTEM *system, int *timeout);
FMOD_RESULT FMOD_System_SetUserData(FMOD_SYSTEM *system, void *userdata);
FMOD_RESULT FMOD_System_GetUserData(FMOD_SYSTEM *system, void **userdata);

#ifdef __cplusplus
}
#endif
#endif /* FMODVITA_FMOD_H */
