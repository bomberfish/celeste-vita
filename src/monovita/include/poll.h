/* Minimal <poll.h> for the PS Vita.
 *
 * vitasdk's newlib ships no poll.h, so every POLL* constant a caller tests came
 * out as 0 -- which turns corefx's `switch (revents)` over them into duplicate
 * case labels and a compile error. Distinct values fix that.
 *
 * poll() itself is a stub: there is nothing to poll here. corefx's System.Native
 * only needs it for pipes and sockets, which this port does not use, and
 * returning -1/ENOSYS is the honest answer rather than pretending readiness.
 */

#ifndef MONOVITA_POLL_H
#define MONOVITA_POLL_H

#include <sys/types.h>

#define POLLIN     0x0001
#define POLLPRI    0x0002
#define POLLOUT    0x0004
#define POLLERR    0x0008
#define POLLHUP    0x0010
#define POLLNVAL   0x0020
#define POLLRDNORM 0x0040
#define POLLRDBAND 0x0080
#define POLLWRNORM 0x0100
#define POLLWRBAND 0x0200

typedef unsigned int nfds_t;

struct pollfd {
	int   fd;
	short events;
	short revents;
};

#ifdef __cplusplus
extern "C" {
#endif

int poll (struct pollfd *fds, nfds_t nfds, int timeout);

#ifdef __cplusplus
}
#endif

#endif /* MONOVITA_POLL_H */
