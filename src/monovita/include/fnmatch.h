/* Minimal <fnmatch.h> for the PS Vita.
 *
 * newlib has none. corefx's System.Native uses fnmatch for the pattern side of
 * directory enumeration, which .NET reaches through Directory.GetFiles and
 * friends -- so this has to actually work, not just link.
 */

#ifndef MONOVITA_FNMATCH_H
#define MONOVITA_FNMATCH_H

#define FNM_NOMATCH  1

#define FNM_NOESCAPE (1 << 0)
#define FNM_PATHNAME (1 << 1)
#define FNM_PERIOD   (1 << 2)
#define FNM_CASEFOLD (1 << 4)

#ifdef __cplusplus
extern "C" {
#endif

int fnmatch (const char *pattern, const char *string, int flags);

#ifdef __cplusplus
}
#endif

#endif /* MONOVITA_FNMATCH_H */
