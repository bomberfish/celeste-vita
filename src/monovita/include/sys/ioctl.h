/* Minimal <sys/ioctl.h> for the Mono build on PS Vita.
 *
 * Wanted by console-unix.c (terminal size, FIONREAD) and w32socket-unix.c
 * (readable-byte count on a socket). newlib provides neither the header nor
 * ioctl(). See src/monovita/vita_termios.c for the behaviour: it fails rather
 * than inventing answers, because a wrong FIONREAD would make callers read
 * data that is not there.
 */
#ifndef MONOVITA_SYS_IOCTL_H
#define MONOVITA_SYS_IOCTL_H

#define FIONREAD  0x541B
#define FIONBIO   0x5421
#define TIOCGWINSZ 0x5413

struct winsize
{
	unsigned short ws_row;
	unsigned short ws_col;
	unsigned short ws_xpixel;
	unsigned short ws_ypixel;
};

#ifdef __cplusplus
extern "C" {
#endif

int ioctl(int fd, unsigned long request, ...);

#ifdef __cplusplus
}
#endif

#endif /* MONOVITA_SYS_IOCTL_H */
