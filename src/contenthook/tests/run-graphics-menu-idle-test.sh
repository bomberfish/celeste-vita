#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -nologo -out:work/host/graphics-menu-idle-test.exe \
    src/contenthook/tests/graphics-menu-idle-test.cs \
    src/contenthook/GraphicsMenu.cs src/contenthook/ButtonAssign.cs
mono work/host/graphics-menu-idle-test.exe
