#!/bin/bash
# Android old-place readings after a seek (src/seekvelho.h).
#   bash tests/seekvelho.sh
set -eu
cd "$(dirname "$0")/.."
DIR=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-seekvelho.XXXXXX")
trap 'rm -rf "$DIR"' EXIT
cc -Isrc -O1 -Wall -Wextra -o "$DIR/t" tests/seekvelho.c -lm
"$DIR/t"
# The Android glue: both position callbacks go through the rule, the seek arms it.
grep -q 'nv_seekvelho_armar(&seekVelho' src/video_android.c || { echo "seekvelho: FAILED - video_buscar does not arm"; exit 1; }
[ "$(grep -c 'seekVelhoDescartar(ms / 1000.0)' src/video_android.c)" = 2 ] || {
  echo "seekvelho: FAILED - nativePos and nativeRelogio must both check"; exit 1; }
echo "seekvelho glue: ok"
