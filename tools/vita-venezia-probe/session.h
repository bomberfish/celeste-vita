#ifndef VNZ_PROBE_SESSION_H
#define VNZ_PROBE_SESSION_H

/* Private probe ABI. The kernel copies this descriptor before validating it. */
typedef struct {
    void *image;
    unsigned size;
    unsigned entry;
    unsigned decoder;
    unsigned fixture_bytes;
    unsigned repeats;
} VnzProbeImage;

int vnzProbeRunSession(const VnzProbeImage *image);

/* Load the user shim after the kernel module so its strong syscall import
 * is linked at load time. Unload it only after the session has returned. */
int vnz_probe_session_bind(void);
int vnz_probe_session_call(const VnzProbeImage *image);
int vnz_probe_session_unbind(void);

#endif
