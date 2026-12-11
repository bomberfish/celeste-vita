#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -nologo -out:work/host/touch-idle-test.exe \
  src/contenthook/tests/touch-idle-test.cs \
  src/contenthook/TouchMenu.cs src/contenthook/VitaControls.cs src/contenthook/DecorativeBudget.cs \
  src/contenthook/DebugScene.cs src/contenthook/VitaLifecycle.cs src/contenthook/ExitSave.cs
mono work/host/touch-idle-test.exe
