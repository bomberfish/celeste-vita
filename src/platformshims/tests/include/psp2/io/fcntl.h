typedef int SceUID;
typedef unsigned int SceSize;
#define SCE_O_RDONLY 1
#define SCE_SEEK_SET 0
#define SCE_SEEK_END 2
SceUID sceIoOpen(const char *, int, int);
int sceIoClose(SceUID);
int sceIoLseek(SceUID, int, int);
int sceIoRead(SceUID, void *, SceSize);
