#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
if [ "$(uname -s)" = Darwin ]; then
    native_compiler=(clang -dynamiclib -arch x86_64 -arch arm64)
    native_library=libceleste-pathfinder.dylib
    export DYLD_LIBRARY_PATH="$PWD/work/host${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
else
    native_compiler=(cc -shared -fPIC -pthread)
    native_library=libceleste-pathfinder.so
    export LD_LIBRARY_PATH="$PWD/work/host${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
build_native() {
    "${native_compiler[@]}" -O2 -Wall -Wextra -Werror -fno-fast-math -ffp-contract=off \
        "$1" -o "$2/$native_library"
}
build_native src/platformshims/vita_pathfinder.c work/host
mcs -define:PATHFINDER_HOST -out:work/host/pathfinder-grid-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/PathfinderGrid.cs src/contenthook/SceneIntervals.cs \
    src/contenthook/PathfinderNative.cs \
    src/contenthook/tests/pathfinder-grid-test.cs
mono work/host/pathfinder-grid-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
mono work/host/pathfinder-grid-test.exe "$1" "$2" native

# Force queue exhaustion in a separate test library. Recovery must rebuild
# partially visited cells and produce the exact original result.
limited=work/host/pathfinder-limited
mkdir -p "$limited"
sed 's/#define MAX_PENDING 65536/#define MAX_PENDING 64/' \
    src/platformshims/vita_pathfinder.c > "$limited/vita_pathfinder.c"
build_native "$limited/vita_pathfinder.c" "$limited"
cp work/host/pathfinder-grid-test.exe "$limited/"
DYLD_LIBRARY_PATH="$PWD/$limited" LD_LIBRARY_PATH="$PWD/$limited" \
    mono "$limited/pathfinder-grid-test.exe" "$1" "$2" native fallback
