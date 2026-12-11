/* Terminal and ioctl stubs for the Mono runtime on PS Vita.
 *
 * There is no controlling terminal on a Vita, so every one of these reports
 * failure with ENOTTY rather than pretending to succeed. That is the truthful
 * answer and it is also the safe one: Mono's console code checks these return
 * values and falls back to a non-interactive console, whereas a faked success
 * would leave it believing it had raw-mode input.
 *
 * ioctl(FIONREAD) is the one worth being careful about -- returning a made-up
 * byte count would make callers attempt reads that block or read garbage, so it
 * fails too.
 */

#include <errno.h>
#include <stdarg.h>

#include "include/termios.h"
#include "include/sys/ioctl.h"

int tcgetattr(int fd, struct termios *t)
{
	(void) fd; (void) t;
	errno = ENOTTY;
	return -1;
}

int tcsetattr(int fd, int actions, const struct termios *t)
{
	(void) fd; (void) actions; (void) t;
	errno = ENOTTY;
	return -1;
}

int tcflush(int fd, int queue)
{
	(void) fd; (void) queue;
	errno = ENOTTY;
	return -1;
}

int ioctl(int fd, unsigned long request, ...)
{
	(void) fd; (void) request;
	errno = ENOTTY;
	return -1;
}
