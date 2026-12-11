#!/usr/bin/env bash
# Desktop checks of the compiled hooks (src/fasthook) against the player's own
# FNA.dll/Celeste.exe, in build/fasthook-test (game files never enter the repo).
# Desktop Mono does not enforce member access here, so the real assemblies work.
set -euo pipefail
cd "$(dirname "$0")/../../.."
T=build/fasthook-test; mkdir -p $T/root/aot
cp dist/vita/Celeste/FNA.dll dist/vita/Celeste/Celeste.exe build/fasthook/CelesteVitaFast.dll dist/managed/CelesteVitaContent.dll $T/
cp build/fasthook/CelesteVitaFast.dll $T/root/aot/ && : > $T/root/compiled-hooks.txt && : > $T/root/hidden-spinners.txt
mcs -nologo -r:$T/FNA.dll -r:$T/CelesteVitaContent.dll -out:$T/check.exe tools/tests/fasthook/check.cs
mcs -nologo -r:$T/CelesteVitaContent.dll -out:$T/check-render.exe tools/tests/fasthook/check-render.cs
(cd $T && mono check.exe && mono check-render.exe root)
mcs -nologo -out:$T/check-collide.exe tools/tests/fasthook/check-collide.cs
(cd $T && mono check-collide.exe)
mcs -nologo -out:$T/check-rider.exe tools/tests/fasthook/check-rider.cs
(cd $T && mono check-rider.exe)
mcs -nologo -r:System.Core.dll -out:$T/check-floaty.exe tools/tests/fasthook/check-floaty.cs
(cd $T && mono check-floaty.exe)
mcs -nologo -out:$T/check-interval.exe tools/tests/fasthook/check-interval.cs
(cd $T && mono check-interval.exe)
