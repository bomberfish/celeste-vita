/* Host stand-ins so src/monovita/vita_aot_loader.c runs on a PC: POSIX file I/O,
 * a malloc'd "VM block" with a fixed virtual base, and fake external addresses
 * that the reference link defines with --defsym. */
#include <stdio.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
typedef int SceUID;
typedef unsigned int SceSize;
typedef struct { long long st_size; } SceIoStat;
#define SCE_O_RDONLY O_RDONLY
static inline int sceIoGetstat (const char *p, SceIoStat *st) { struct stat s; if (stat (p, &s)) return -1; st->st_size = s.st_size; return 0; }
static inline SceUID sceIoOpen (const char *p, int f, int m) { (void) m; return open (p, f); }
static inline int sceIoRead (SceUID fd, void *b, SceSize n) { return (int) read (fd, b, n); }
static inline int sceIoClose (SceUID fd) { return close (fd); }
static inline unsigned long long sceKernelGetProcessTimeWide (void) { return 0; }
void monovita_logf (const char *fmt, ...);
void mono_aot_register_module (void **aot_info);
void *vita_codeman_alloc_image (size_t size, const char *tag);
static inline void vita_codeman_begin_write (void) { }
static inline void vita_codeman_end_write (void) { }
static inline void vita_codeman_flush_icache (void *p, size_t n) { (void) p; (void) n; }
extern uint32_t aot_test_vbase;
#define AOT_IMAGE_VBASE(image) aot_test_vbase
extern uint32_t aot_test_dbase;
#define AOT_DATA_VBASE(data) aot_test_dbase
#define AOT_DATA_ALLOC(size) calloc (1, (size))
#define AOT_DATA_FREE(p) free (p)
void *find_external (const char *name);
static void (*monovita_host_log_flush) (void);
extern void *aot_test_obj;
