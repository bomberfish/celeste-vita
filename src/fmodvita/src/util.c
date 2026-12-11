/* util.c -- logging, file I/O and small helpers shared by the fmodvita layers. */

#include <stdarg.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>

#include "fmodvita_internal.h"

/* Where diagnostics go. NULL means stderr, which is the right default for the
 * host test harnesses and wrong on the console -- see fv_set_log. */
static fv_log_fn g_log;

void fv_set_log(fv_log_fn fn)
{
    g_log = fn;
}

void fv_logv(const char *fmt, ...)
{
    va_list ap;

    /* Every one of these was being thrown away on the device.
     *
     * The Vita has no terminal behind stderr, and vitasdk's write(2) cannot be
     * overridden from here (the launcher probed for that and neither printf nor
     * write routed through a local _write), so a native fputs to stderr is
     * discarded silently. This layer is the loudest in the port by design, on
     * the grounds that a silent wrong answer in an audio path is very hard to
     * find from outside -- and none of it was arriving, including the mixer's
     * own "there will be no audio". FNA3D is given a log hook by the launcher
     * for exactly this reason; this is the same arrangement for audio.
     *
     * Formatted into a buffer rather than handed to the sink piecewise, because
     * the sink is a line-oriented log and a partial line from the audio thread
     * would interleave with whatever the game thread is writing. */
    if (g_log != NULL) {
        char line[512];
        int n;

        va_start(ap, fmt);
        n = vsnprintf(line, sizeof(line), fmt, ap);
        va_end(ap);
        if (n < 0)
            return;
        g_log(line);
        return;
    }

    va_start(ap, fmt);
    fputs("[fmodvita] ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

int fv_open_ro(const char *path)
{
    if (!path) return -1;
    return open(path, O_RDONLY, 0);
}

void fv_close(int fd)
{
    if (fd >= 0) close(fd);
}

int fv_pread(int fd, void *buf, unsigned int len, unsigned int off)
{
    unsigned char *p = (unsigned char *)buf;
    unsigned int done = 0;
    if (fd < 0) return -1;
    if (lseek(fd, (off_t)off, SEEK_SET) == (off_t)-1) return -1;
    while (done < len) {
        int n = (int)read(fd, p + done, len - done);
        if (n <= 0) break;
        done += (unsigned int)n;
    }
    return (int)done;
}

long fv_size(int fd)
{
    off_t cur, end;
    if (fd < 0) return -1;
    cur = lseek(fd, 0, SEEK_CUR);
    end = lseek(fd, 0, SEEK_END);
    lseek(fd, cur, SEEK_SET);
    return (long)end;
}

int fv_stricmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return ca - cb;
        if (ca == 0) return 0;
    }
}

/* xorshift32: the mixer picks playlist entries from the audio thread, so this
 * must not touch libc's shared rand() state. */
static unsigned int g_rngState = 0x9E3779B9u;

unsigned int fv_rand(void)
{
    unsigned int x = g_rngState;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_rngState = x;
    return x;
}
