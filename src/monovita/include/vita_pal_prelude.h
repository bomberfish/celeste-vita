/* Force-included ahead of corefx's System.Native sources.
 *
 * They expect a few GNU/BSD extensions that vitasdk's newlib declares in some
 * form but does not expose: getline is present only as __getdelim (stdio.h even
 * says so: "getline - see __getline for now"). Declaring it here, with the
 * implementation in vita_system_native.c, is less invasive than patching the
 * upstream sources -- there is nothing wrong with them, they are just newer than
 * this libc.
 */

#ifndef MONOVITA_PAL_PRELUDE_H
#define MONOVITA_PAL_PRELUDE_H

#include <stdio.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

ssize_t getline (char **lineptr, size_t *n, FILE *stream);

#ifdef __cplusplus
}
#endif

#endif /* MONOVITA_PAL_PRELUDE_H */
