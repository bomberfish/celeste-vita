#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/dialogue-voice-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/DialogueVoiceWait.cs \
    src/contenthook/tests/dialogue-voice-test.cs
mono work/host/dialogue-voice-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
