/* Minimal <termios.h> for the Mono build on PS Vita.
 *
 * mono/metadata/console-unix.c drives an interactive terminal: raw mode, echo
 * control, break handling. A Vita has no controlling terminal at all, so newlib
 * ships no termios and the file fails with ~30 errors.
 *
 * The honest shape of this is not "pretend it works" -- it is "there is no
 * terminal". The declarations here exist so the file compiles; the definitions
 * in src/monovita/vita_termios.c all report failure (-1/ENOTTY), which is
 * exactly what a process with no tty should see. Console.ReadKey and friends
 * will therefore fail rather than silently misbehave, and Celeste never uses
 * them.
 */
#ifndef MONOVITA_TERMIOS_H
#define MONOVITA_TERMIOS_H

#include <sys/types.h>

typedef unsigned int tcflag_t;
typedef unsigned char cc_t;
typedef unsigned int speed_t;

#define NCCS 32

struct termios
{
	tcflag_t c_iflag;
	tcflag_t c_oflag;
	tcflag_t c_cflag;
	tcflag_t c_lflag;
	cc_t     c_line;
	cc_t     c_cc[NCCS];
	speed_t  c_ispeed;
	speed_t  c_ospeed;
};

/* c_lflag */
#define ECHO   0x0008
#define ICANON 0x0002
#define ISIG   0x0001
#define IEXTEN 0x8000

/* c_iflag */
#define IGNBRK 0x0001
#define BRKINT 0x0002
#define IXON   0x0400
#define ICRNL  0x0100
#define INLCR  0x0040
#define IGNCR  0x0080
#define IXOFF  0x1000
#define IXANY  0x0800
#define ISTRIP 0x0020
#define PARMRK 0x0008
#define INPCK  0x0010

/* c_oflag */
#define OPOST  0x0001

/* c_cc indices */
#define VMIN   6
#define VTIME  5

/* tcsetattr actions */
#define TCSANOW   0
#define TCSADRAIN 1
#define TCSAFLUSH 2

/* tcflush queues */
#define TCIFLUSH  0
#define TCOFLUSH  1
#define TCIOFLUSH 2

#ifdef __cplusplus
extern "C" {
#endif

int tcgetattr(int fd, struct termios *t);
int tcsetattr(int fd, int actions, const struct termios *t);
int tcflush(int fd, int queue);

#ifdef __cplusplus
}
#endif

#endif /* MONOVITA_TERMIOS_H */
