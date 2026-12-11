#ifndef VV_TRACE_H
#define VV_TRACE_H

/* Optional diagnostic sink supplied by the test transport, never by FMOD. */
#ifdef VV_ENABLE_TRACE
void vv_trace(unsigned stage, unsigned detail);
#define VV_TRACE(stage, detail) vv_trace(stage, detail)
#else
#define VV_TRACE(stage, detail) ((void) 0)
#endif

#endif
