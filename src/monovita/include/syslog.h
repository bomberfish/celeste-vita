/* Minimal <syslog.h> for the PS Vita.
 *
 * newlib has no syslog. corefx's System.Native includes this header for a couple
 * of diagnostic calls, and Mono's own console code references the level
 * constants. There is no system log to write to on a console, so the levels are
 * the standard values and the calls are no-ops -- the port's diagnostics go to a
 * log file instead (see src/monovita/mono_boot.c).
 *
 * Same approach as include/termios.h: provide the shape the code compiles
 * against, and be honest in the implementation about doing nothing.
 */

#ifndef MONOVITA_SYSLOG_H
#define MONOVITA_SYSLOG_H

#include <stdarg.h>

/* Priorities, in the traditional order. */
#define LOG_EMERG   0
#define LOG_ALERT   1
#define LOG_CRIT    2
#define LOG_ERR     3
#define LOG_WARNING 4
#define LOG_NOTICE  5
#define LOG_INFO    6
#define LOG_DEBUG   7

/* Facilities. Only the values matter; nothing consumes them here. */
#define LOG_KERN    (0 << 3)
#define LOG_USER    (1 << 3)
#define LOG_DAEMON  (3 << 3)
#define LOG_LOCAL0  (16 << 3)

/* openlog options. */
#define LOG_PID     0x01
#define LOG_CONS    0x02
#define LOG_ODELAY  0x04
#define LOG_NDELAY  0x08
#define LOG_PERROR  0x20

#define LOG_UPTO(pri) ((1 << ((pri) + 1)) - 1)

#ifdef __cplusplus
extern "C" {
#endif

void openlog (const char *ident, int option, int facility);
void closelog (void);
void syslog (int priority, const char *format, ...);
void vsyslog (int priority, const char *format, va_list args);
int  setlogmask (int mask);

#ifdef __cplusplus
}
#endif

#endif /* MONOVITA_SYSLOG_H */
