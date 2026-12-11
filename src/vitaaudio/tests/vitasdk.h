#ifndef PREFETCH_HOST_VITASDK_H
#define PREFETCH_HOST_VITASDK_H
#include <stdint.h>
typedef int SceUID;
typedef struct {
    unsigned size, size_user, size_cdram;
} SceKernelFreeMemorySizeInfo;
int sceKernelGetFreeMemorySize(SceKernelFreeMemorySizeInfo *);
#define SCE_EVENT_WAITCLEAR 1
int sceKernelCreateSema(const char *, int, int, int, void *);
int sceKernelWaitSema(int, int, void *);
int sceKernelSignalSema(int, int);
int sceKernelDeleteSema(int);
int sceKernelCreateEventFlag(const char *, int, int, void *);
int sceKernelWaitEventFlag(int, unsigned, unsigned, unsigned *, void *);
int sceKernelSetEventFlag(int, unsigned);
int sceKernelDeleteEventFlag(int);
int sceKernelCreateThread(const char *, int (*)(unsigned, void *), int, int, int, int, void *);
int sceKernelStartThread(int, unsigned, void *);
int sceKernelWaitThreadEnd(int, int *, void *);
int sceKernelDeleteThread(int);
uint64_t sceKernelGetSystemTimeWide(void);
int sceKernelDelayThread(unsigned);
#endif
