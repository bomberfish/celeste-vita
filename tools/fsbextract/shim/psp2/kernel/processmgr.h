/* Host shim: src/fmodvita/src/fsb5.c uses one Vita clock call for its read-timing
 * counters. Everything else in that file is portable C, so this is all that stands
 * between the port's verified FSB5 + Vorbis decode path and running on a desktop. */
#ifndef CV_HOST_SHIM_PROCESSMGR_H
#define CV_HOST_SHIM_PROCESSMGR_H
#include <stdint.h>
#include <sys/time.h>
static inline uint64_t sceKernelGetSystemTimeWide(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (uint64_t) tv.tv_sec * 1000000ull + (uint64_t) tv.tv_usec;
}
static inline uint64_t sceKernelGetProcessTimeWide(void) { return sceKernelGetSystemTimeWide(); }
#endif
