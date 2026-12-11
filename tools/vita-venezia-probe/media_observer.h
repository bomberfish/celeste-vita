#ifndef VV_MEDIA_OBSERVER_H
#define VV_MEDIA_OBSERVER_H

#ifdef VV_MEDIA_OBSERVE
int media_observer_start(int jpeg_thread);
int media_observer_stop(void);
void media_observer_phase(unsigned lane, unsigned phase, unsigned index);
#else
static inline int media_observer_start(int thread) { (void) thread; return 0; }
static inline int media_observer_stop(void) { return 0; }
static inline void media_observer_phase(unsigned lane, unsigned phase, unsigned index)
{
    (void) lane;
    (void) phase;
    (void) index;
}
#endif

#endif
