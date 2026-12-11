# FAGDec with installed reF00D hooks

Source: https://github.com/TeamFAPS/PSVita-RE-tools

This small patch routes all five AuthMgr operations through Modulemgr's imported
stubs, where the installed reF00D hooks live. It does not install reF00D, contain
keys, change plugin configuration, or decrypt PFS storage by itself.

Verified against both FMOD builds in the owner's PCSE01426 copy. Both rebuilt
ELFs matched their original SHA256 digests. See `docs/audio-2026-09-16.md` for
PFS staging, explicit path_id=23, license validation, CDRAM buffer selection for
the larger logging module, reconstruction, and the local diagnostic client.

Apply from the PSVita-RE-tools checkout root with `patch -p1`. Modern VitaSDK
also needs the API/build updates recorded in the local diagnostic tree; this
patch isolates the authentication fix from those compatibility changes.
