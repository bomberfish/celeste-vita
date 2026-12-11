/* Native FMOD diagnostic; bypasses Mono/loading and never changes game saves. */
#include <vitasdk.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "fmod.h"
#include "fmod_studio.h"
extern FMOD_RESULT FMOD_Channel_Stop(FMOD_CHANNEL *);
#define ROOT "ux0:data/Celeste/audio-probe/"
int _newlib_heap_size_user = 8 * 1024 * 1024;
static SceUID log_lock;
static FMOD_SYSTEM *core;
static FMOD_STUDIO_SYSTEM *studio;
static FMOD_DSP *meter;
/* FMOD callbacks may run under mixer/file locks. Queue their text and let the
 * main thread perform file I/O after returning from FMOD. Never wait in a callback. */
static char messages[32][1024];
static volatile int message_lock, message_count;
static volatile unsigned dropped;
static void deferred(const char *fmt, ...) {
    if (__sync_lock_test_and_set(&message_lock, 1)) { __sync_fetch_and_add(&dropped, 1); return; }
    if (message_count < 32) {
        va_list args; va_start(args, fmt);
        vsnprintf(messages[message_count++], 1024, fmt, args); va_end(args);
    } else __sync_fetch_and_add(&dropped, 1);
    __sync_lock_release(&message_lock);
}
static void note(const char *fmt, ...) {
    char line[2048]; va_list args; va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args); va_end(args);
    sceKernelWaitSema(log_lock, 1, NULL);
    SceUID fd = sceIoOpen(ROOT "native.log", SCE_O_WRONLY|SCE_O_CREAT|SCE_O_APPEND, 0777);
    if (fd >= 0) {
        if (!__sync_lock_test_and_set(&message_lock, 1)) {
            for (int i=0; i<message_count; i++) {
                sceIoWrite(fd, messages[i], strlen(messages[i])); sceIoWrite(fd, "\n", 1);
            }
            message_count=0;
            __sync_lock_release(&message_lock);
        }
        sceIoWrite(fd, line, strlen(line)); sceIoWrite(fd, "\n", 1); sceIoClose(fd);
    }
    sceKernelSignalSema(log_lock, 1);
}
static FMOD_RESULT debug_cb(FMOD_DEBUG_FLAGS f, const char *file, int line, const char *func, const char *msg) {
    deferred("DEBUG %x %s:%d %s: %s", f, file ? file : "", line, func ? func : "", msg ? msg : "");
    return FMOD_OK;
}
static FMOD_RESULT error_cb(FMOD_SYSTEM *s, FMOD_SYSTEM_CALLBACK_TYPE t, void *a, void *b, void *u) {
    (void)s; (void)b; (void)u;
    if (t == 128 && a) {
        const char **fn=(const char**)((char*)a+12), **params=(const char**)((char*)a+16);
        deferred("ERROR result=%d %s(%s)", *(int*)a, *fn ? *fn : "?", *params ? *params : "");
    }
    return FMOD_OK;
}
static void observe(const char *label, FMOD_CHANNEL *channel, FMOD_STUDIO_EVENTINSTANCE *event) {
    for (int tick=0; tick<160; ++tick) {
        FMOD_Studio_System_Update(studio);
        sceKernelDelayThread(50000);
        if (tick % 20 != 19) continue;
        float dsp=0,stream=0,geom=0,update=0,total=0;
        int playing=0,real=0; unsigned position=0;
        FMOD_System_GetCPUUsage(core,&dsp,&stream,&geom,&update,&total);
        FMOD_System_GetChannelsPlaying(core,&playing,&real);
        if(channel) FMOD_Channel_GetPosition(channel,&position,FMOD_TIMEUNIT_PCM);
        FMOD_DSP_METERING_INFO info={0};
        int meterrc=meter?FMOD_DSP_GetMeteringInfo(meter,NULL,&info):-1;
        int state=-1;
        if(event) FMOD_Studio_EventInstance_GetPlaybackState(event,&state);
        note("OBS %s sec=%d channels=%d real=%d position_pcm=%u state=%d dsp=%.2f stream=%.2f total=%.2f meter=%d n=%d peak=%.6f rms=%.6f",label,(tick+1)/20,playing,real,position,state,dsp,stream,total,meterrc,info.numchannels,info.peaklevel[0],info.rmslevel[0]);
    }
}
static void core_test(const char *path, const char *label, unsigned mode) {
    void *parent=NULL, *sound=NULL, *channel=NULL;
    note("TEST %s file=%s mode=%08x",label,path,mode);
    int rc=FMOD_System_CreateSound(core,path,mode,NULL,&parent);
    note("CREATE result=%d",rc);
    if(rc!=0 || !parent) return;
    int n=0; FMOD_Sound_GetNumSubSounds(parent,&n); sound=parent;
    if(n>0) { rc=FMOD_Sound_GetSubSound(parent,0,&sound); if(rc!=0) goto release; }
    int type=0,format=0,channels=0,bits=0; unsigned length=0;
    FMOD_Sound_GetFormat(sound,&type,&format,&channels,&bits);
    FMOD_Sound_GetLength(sound,&length,FMOD_TIMEUNIT_PCM);
    note("FORMAT subs=%d type=%d format=%d channels=%d bits=%d pcm=%u",n,type,format,channels,bits,length);
    rc=FMOD_System_PlaySound(core,sound,NULL,0,&channel);
    note("PLAY result=%d",rc);
    if(rc==0) { observe(label,channel,NULL); FMOD_Channel_Stop(channel); }
release:
    note("RELEASE result=%d",FMOD_Sound_Release(parent));
}
static int bank(const char *path, void **out) {
    int rc=FMOD_Studio_System_LoadBankFile(studio,path,0,out);
    note("BANK %s result=%d",path,rc); return rc;
}
static void studio_test(const char *path, const char *eventpath) {
    void *music=NULL,*desc=NULL,*event=NULL;
    if(bank(path,&music))return;
    int rc=FMOD_Studio_System_GetEvent(studio,eventpath,&desc);
    note("EVENT %s result=%d",eventpath,rc);
    if(!rc) {
        rc=FMOD_Studio_EventDescription_CreateInstance(desc,&event);
        note("INSTANCE result=%d",rc);
        if(!rc) {
            note("START result=%d",FMOD_Studio_EventInstance_Start(event));
            observe(eventpath,NULL,event);
            FMOD_Studio_EventInstance_Stop(event,1);
            FMOD_Studio_EventInstance_Release(event);
        }
    }
    FMOD_Studio_Bank_Unload(music);
}
int main(void) {
    sceIoMkdir("ux0:data/Celeste/audio-probe",0777);
    sceIoRemove(ROOT "native.log");
    log_lock=sceKernelCreateSema("audio_probe_log",0,1,1,NULL);
    scePowerSetArmClockFrequency(444); scePowerSetBusClockFrequency(222);
    note("Native FMOD probe starting");
    note("net=%08x",sceSysmoduleLoadModule(SCE_SYSMODULE_NET));
    note("audiocodec=%08x",sceSysmoduleLoadModule(SCE_SYSMODULE_AUDIOCODEC));
    note("fios=%08x",sceKernelLoadStartModule("vs0:sys/external/libfios2.suprx",0,NULL,0,NULL,NULL));
    note("libc=%08x",sceKernelLoadStartModule("vs0:sys/external/libc.suprx",0,NULL,0,NULL,NULL));
    char module[256]="ux0:data/Celeste/fmod/libfmodstudio.suprx";
    FILE *f=fopen(ROOT "module.txt","r");
    if(f){if(fgets(module,sizeof(module),f))module[strcspn(module,"\r\n")]=0;fclose(f);}
    int uid=sceKernelLoadStartModule(module,0,NULL,0,NULL,NULL);
    note("module=%s load=%08x",module,uid); if(uid<0)goto done;
    note("Debug_Initialize=%d",FMOD_Debug_Initialize(3,FMOD_DEBUG_MODE_CALLBACK,debug_cb,NULL));
    void *pool=NULL; int poolid=sceKernelAllocMemBlock("audio_probe_pool",SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,48*1024*1024,NULL);
    if(poolid<0 || sceKernelGetMemBlockBase(poolid,&pool)<0) { note("POOL failed %08x",poolid); goto done; }
    note("Memory_Initialize=%d",FMOD_Memory_Initialize(pool,48*1024*1024,NULL,NULL,NULL,0xffffffff));
    void *s=NULL,*c=NULL; int rc=FMOD_Studio_System_Create(&s,0x00011000); studio=s;
    note("Studio_Create=%d",rc); if(rc)goto done;
    rc=FMOD_Studio_System_GetLowLevelSystem(studio,&c); core=c;
    note("GetLowLevelSystem=%d",rc);if(rc)goto done;
    unsigned version=0; rc=FMOD_System_GetVersion(core,&version);
    note("GetVersion=%d version=%08x",rc,version);
    FMOD_System_SetCallback(core,error_cb,128);
    FMOD_ADVANCEDSETTINGS adv={0};adv.cbSize=sizeof(adv);
    rc=FMOD_System_GetAdvancedSettings(core,&adv);
    note("GetAdvancedSettings=%d size=%d",rc,adv.cbSize);
    if(!rc){adv.maxAT9Codecs=2;adv.maxVorbisCodecs=12;note("SetAdvancedSettings=%d",FMOD_System_SetAdvancedSettings(core,&adv));}
    FMOD_System_SetSoftwareChannels(core,24);
    rc=FMOD_Studio_System_Initialize(studio,128,0,0,NULL);
    note("Studio_Initialize=%d",rc);if(rc)goto done;
    void *master=NULL,*dsp=NULL;
    FMOD_System_GetMasterChannelGroup(core,&master);
    if(master && !FMOD_ChannelGroup_GetDSP(master,-1,&dsp)){meter=dsp;note("Metering=%d",FMOD_DSP_SetMeteringEnabled(meter,0,1));}
    char line[768];f=fopen(ROOT "manifest.txt","r");
    if(f) {
        while(fgets(line,sizeof(line),f)) {
            line[strcspn(line,"\r\n")]=0;if(line[0]=='#'||!line[0])continue;
            char *kind=line,*path=strchr(kind,'|');if(!path)continue;*path++=0;
            char *label=strchr(path,'|');if(!label)continue;*label++=0;
            if(!strcmp(kind,"stream"))core_test(path,label,FMOD_MODE_CREATESTREAM|FMOD_MODE_LOOP_NORMAL|FMOD_MODE__2D);
            else if(!strcmp(kind,"sample"))core_test(path,label,FMOD_MODE_CREATECOMPRESSEDSAMPLE|FMOD_MODE_LOOP_NORMAL|FMOD_MODE__2D);
            else if(!strcmp(kind,"bank")){void *b=NULL;bank(path,&b);}
            else if(!strcmp(kind,"studio"))studio_test(path,label);
        }
        fclose(f);
    }
    note("Studio_Release=%d",FMOD_Studio_System_Release(studio));
done:
    note("PROBE FINISHED");
    sceKernelExitProcess(0);return 0;
}
