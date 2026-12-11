#!/usr/bin/env bash
# Swap only verified, decrypted, compatible FMOD modules supplied by the owner.
# Do not run alongside vita-autoperf.sh or another Vita transfer.
set -euo pipefail
cd "$(dirname "$0")/.."
IP="${1:?usage: use-fmod-logging-build.sh <ip> logging|release|status}"
WHAT="${2:?}"
case "$WHAT" in
  status) exec python3 tools/fmod-module.py status "$IP" ;;
  release) src="work/fmod/libfmodstudio.release.suprx" ;;
  logging) src="work/fmod/libfmodstudio.skyfish-logging.decrypted.suprx" ;;
  *) echo "unknown action '$WHAT'" >&2; exit 2 ;;
esac
exec python3 tools/fmod-module.py install "$IP" "$src"
