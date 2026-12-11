/* Shim: mono/jit/jit.h
 *
 * Mono's public embedding header lives at mono/mini/jit.h in the source tree and
 * only becomes mono/jit/jit.h when Mono is installed into a prefix. The Vita
 * cross-build does not run `make install`, so embedders including the documented
 * path -- which is what src/monovita/mono_boot.c does, correctly -- would fail to
 * find it.
 *
 * Rather than making the embedder include a source-tree-private path, this maps
 * the documented public path onto the real one. Injected via
 * include_directories() from the top-level CMakeLists.
 */
#ifndef CELESTE_VITA_MONO_JIT_SHIM_H
#define CELESTE_VITA_MONO_JIT_SHIM_H

#include "mono/mini/jit.h"

#endif
