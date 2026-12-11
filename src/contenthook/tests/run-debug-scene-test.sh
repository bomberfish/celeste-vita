#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -nologo -out:work/host/debug-scene-test.exe \
  src/contenthook/DebugScene.cs src/contenthook/DebugCrystalExpand.cs \
  src/contenthook/DebugCrystalCycle.cs \
  src/contenthook/StaticClouds.cs src/contenthook/CrystalBorders.cs \
  src/contenthook/RuntimeIL.cs src/contenthook/RuntimeShape.cs \
  src/contenthook/DebugDialogue.cs \
  src/contenthook/tests/debug-scene-test.cs
mono work/host/debug-scene-test.exe
