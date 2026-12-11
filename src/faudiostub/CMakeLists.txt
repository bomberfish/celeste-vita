# Stubs for FNA's song playback. See faudio_stub.c for why these exist and why
# they answer the way they do.
#
# A static library the launcher whole-archives: the P/Invoke table references
# these weakly, and a weak reference does not pull a member out of an archive.
add_library(faudiostub STATIC faudio_stub.c)
target_compile_options(faudiostub PRIVATE -Wall -Wextra)
