#!/bin/bash
# src/mpd.c: the live DASH MPD reader of the Live TV proxy.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-mpd.XXXXXX")
trap 'rm -rf "$work"' EXIT
flags=()
if [ "${SANITIZE:-0}" = 1 ]; then flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer); fi
cc -Wall -Wextra -O1 -g ${flags[@]+"${flags[@]}"} tests/mpd.c src/mpd.c -o "$work/mpd"
"$work/mpd"
