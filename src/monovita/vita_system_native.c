/* The handful of libc functions corefx's System.Native needs and newlib lacks.
 *
 * System.Native is not optional: Mono 6.12's BCL routes File.Exists through
 * Interop.Sys, so nothing managed runs without it (see docs/mono-port.md). Most
 * of it builds from corefx's own sources once given a hand-written pal_config.h
 * -- these are the leftovers.
 */

#include "vita_pal_prelude.h"

#include "mono_boot.h"

#include <errno.h>
#include <fnmatch.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

/* newlib has the machinery under a different name: stdio.h declares __getdelim
 * and notes "getline - see __getline for now". So this is a rename, not an
 * implementation. */
ssize_t
getline (char **lineptr, size_t *n, FILE *stream)
{
	return __getdelim (lineptr, n, '\n', stream);
}

/* No poll on this platform.
 *
 * corefx reaches for it on pipe and socket paths, neither of which this port
 * uses: Celeste's file access goes through the ordinary open/read/stat calls,
 * and its networking is disabled. Failing with ENOSYS is the honest answer --
 * claiming readiness would send callers into reads that then block or fail in a
 * much more confusing place.
 */
int
poll (struct pollfd *fds, nfds_t nfds, int timeout)
{
	(void) fds; (void) nfds; (void) timeout;
	errno = ENOSYS;
	return -1;
}

/* ------------------------------------------------------------ file locking */

/* No advisory locking, and nothing to contend with.
 *
 * A Vita runs one game at a time and nothing else opens these files, so the lock
 * a caller wants is already effectively held. Reporting success is therefore
 * truthful about the outcome, where ENOSYS would make .NET treat ordinary file
 * opens as failures. */
int
flock (int fd, int operation)
{
	(void) fd; (void) operation;
	return 0;
}

/* Nothing to flush globally: writes go through sceIo, which does not keep a
 * process-wide dirty page cache for us to push. */
void
sync (void)
{
}

/* The Vita's filesystems have no symbolic links, so this cannot succeed.
 * EPERM is what a POSIX filesystem that does not support them returns. */
int
symlink (const char *target, const char *linkpath)
{
	(void) target; (void) linkpath;
	errno = EPERM;
	return -1;
}

/* ------------------------------------------------------- pattern matching */

/* fnmatch, enough of it to be correct for .NET's file globbing.
 *
 * Supports '*', '?', '[...]' with ranges and '!'/'^' negation, backslash escapes
 * unless FNM_NOESCAPE, FNM_CASEFOLD, and FNM_PATHNAME (in which case neither '*'
 * nor '?' nor a bracket set matches '/'). That is the whole surface
 * System.IO.Enumeration asks for.
 *
 * Recursive on '*' rather than backtracking iteratively: patterns here come from
 * search strings like "*.data", so the depth is bounded by the number of stars,
 * not by the path length.
 */
static int
fold (int c, int flags)
{
	if ((flags & FNM_CASEFOLD) && c >= 'A' && c <= 'Z')
		return c - 'A' + 'a';
	return c;
}

int
fnmatch (const char *pattern, const char *string, int flags)
{
	const char *p = pattern;
	const char *s = string;

	while (*p) {
		if (*p == '*') {
			/* Collapse runs of '*', then try every split point. */
			while (*p == '*')
				p++;
			if (*p == '\0') {
				if (flags & FNM_PATHNAME)
					return strchr (s, '/') ? FNM_NOMATCH : 0;
				return 0;
			}
			for (; *s; s++) {
				if ((flags & FNM_PATHNAME) && *s == '/')
					break;
				if (fnmatch (p, s, flags & ~FNM_PERIOD) == 0)
					return 0;
			}
			/* Also allow '*' to match nothing at a '/' boundary. */
			return fnmatch (p, s, flags & ~FNM_PERIOD);
		}

		if (*s == '\0')
			return FNM_NOMATCH;

		if (*p == '?') {
			if ((flags & FNM_PATHNAME) && *s == '/')
				return FNM_NOMATCH;
			p++; s++;
			continue;
		}

		if (*p == '[') {
			const char *set = p + 1;
			int negate = 0, matched = 0;

			if (*set == '!' || *set == '^') {
				negate = 1;
				set++;
			}
			if ((flags & FNM_PATHNAME) && *s == '/')
				return FNM_NOMATCH;

			for (; *set && *set != ']'; set++) {
				int lo = *set;
				if (!(flags & FNM_NOESCAPE) && lo == '\\' && set[1]) {
					set++;
					lo = *set;
				}
				if (set[1] == '-' && set[2] && set[2] != ']') {
					int hi = set[2];
					if (fold (*s, flags) >= fold (lo, flags) &&
					    fold (*s, flags) <= fold (hi, flags))
						matched = 1;
					set += 2;
				} else if (fold (lo, flags) == fold (*s, flags)) {
					matched = 1;
				}
			}
			if (*set != ']')
				return FNM_NOMATCH;   /* unterminated set: no match */
			if (matched == negate)
				return FNM_NOMATCH;
			p = set + 1;
			s++;
			continue;
		}

		if (!(flags & FNM_NOESCAPE) && *p == '\\' && p[1])
			p++;

		if (fold (*p, flags) != fold (*s, flags))
			return FNM_NOMATCH;
		p++; s++;
	}

	return *s == '\0' ? 0 : FNM_NOMATCH;
}


/* ------------------------------------------------- managed console output */

/* Where Console.WriteLine actually ends up.
 *
 * The BCL writes to stdout/stderr through SystemNative_Write. corefx's version
 * calls write(2), which on this platform goes into vitasdk's own descriptor layer
 * and is discarded -- and that layer cannot be overridden: defining _write in the
 * launcher had no effect on either printf or write(), both probed.
 *
 * So the interception happens one level up, where the port is in control. The
 * static P/Invoke table maps the managed EntryPoint "SystemNative_Write" to this
 * function instead of corefx's, which puts the game's own narration -- Celeste
 * prints its version and "BEGIN LOAD" during startup -- into the launcher log.
 * Everything else still goes to the real implementation.
 *
 * Descriptors other than 1 and 2 are handed to write(2) as usual: this is only
 * about the console, not about file I/O.
 */
int32_t
vita_SystemNative_Write (intptr_t fd, const void *buffer, int32_t bufferSize)
{
	static char pending[512];
	static int pendingLen = 0;
	const char *p = (const char *) buffer;
	int32_t i;

	if (fd != 1 && fd != 2)
		return (int32_t) write ((int) fd, buffer, (size_t) bufferSize);

	if (buffer == NULL || bufferSize <= 0)
		return 0;

	for (i = 0; i < bufferSize; i += 1) {
		char c = p[i];
		if (c == '\n' || pendingLen == (int) sizeof (pending) - 1) {
			pending[pendingLen] = '\0';
			if (pendingLen > 0)
				monovita_logf ("game: %s", pending);
			pendingLen = 0;
		} else if (c != '\r') {
			pending[pendingLen++] = c;
		}
	}
	return bufferSize;
}
