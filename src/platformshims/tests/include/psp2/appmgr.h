#include <stdint.h>
typedef struct {
    uint32_t systemEventNum, appEventNum;
    int isSystemUiOverlaid;
    unsigned char reserved[116];
} SceAppMgrAppState;
typedef struct { int systemEvent; unsigned char reserved[60]; } SceAppMgrSystemEvent;
#define SCE_APPMGR_SYSTEMEVENT_ON_RESUME 0x10000003
int _sceAppMgrGetAppState(SceAppMgrAppState *, unsigned, unsigned);
int sceAppMgrReceiveSystemEvent(SceAppMgrSystemEvent *);
int sceAppMgrLaunchAppByUri(int, const char *);
