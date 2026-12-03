#!/bin/bash
# Android frame clock for the subtitles (src/quadrorel.h + src/relogio.c).
#   bash tests/quadrorel.sh
set -eu
cd "$(dirname "$0")/.."
DIR=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-quadrorel.XXXXXX")
trap 'rm -rf "$DIR"' EXIT
cc -Isrc -O1 -Wall -Wextra -o "$DIR/t" tests/quadrorel.c src/relogio.c -lm
"$DIR/t"
# The Android glue: Kotlin sends each frame, C feeds the clock and holds the
# position readings back only while frames flow; the Style row is Android's.
grep -q 'nativeQuadro(ptsUs, releaseNs, geracaoNative)' android/app/src/main/java/space/nuvio/nativelegacy/NvPlayer.kt || {
  echo "quadrorel: FAILED - the frame listener does not send frames"; exit 1; }
grep -q 'Java_space_nuvio_nativelegacy_NvPlayer_nativeQuadro' src/video_android.c || {
  echo "quadrorel: FAILED - no nativeQuadro in video_android.c"; exit 1; }
grep -q 'if (!nv_quadro_fluindo(quadroRel.ult, agora))' src/video_android.c || {
  echo "quadrorel: FAILED - position readings are not held back while frames flow"; exit 1; }
grep -B1 'EST_QUADRO,   /\*' src/faixas.c | grep -q '#ifdef NV_ANDROID' || {
  echo "quadrorel: FAILED - the Frame sync row is not Android-only"; exit 1; }
echo "quadrorel glue: ok"
