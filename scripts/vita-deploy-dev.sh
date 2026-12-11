#!/usr/bin/env bash
# Push the freshly built launcher and managed hook DLL to CELE00001, verified.
set -euo pipefail
cd "$(dirname "$0")/.."
IP="${1:?usage: vita-deploy-dev.sh <ip>}"
TMP=$(mktemp -d)
bash scripts/vita-push.sh "$IP" build/src/launcher/celeste-vita.self CELE00001
curl -fsS -T dist/managed/CelesteVitaContent.dll "ftp://$IP:1337/ux0:/app/CELE00001/managed/CelesteVitaContent.dll"
curl -fsS "ftp://$IP:1337/ux0:/app/CELE00001/eboot.bin" -o "$TMP/e"
curl -fsS "ftp://$IP:1337/ux0:/app/CELE00001/managed/CelesteVitaContent.dll" -o "$TMP/d"
cmp build/src/launcher/celeste-vita.self "$TMP/e" && cmp dist/managed/CelesteVitaContent.dll "$TMP/d" && echo "deployed and verified"
rm -rf "$TMP"
