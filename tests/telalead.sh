#!/bin/bash
# Screen look-ahead for the subtitles (src/telalead.h + src/relogio.c).
#   bash tests/telalead.sh
set -eu
cd "$(dirname "$0")/.."
DIR=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-telalead.XXXXXX")
trap 'rm -rf "$DIR"' EXIT
cc -Isrc -O1 -Wall -Wextra -o "$DIR/t" tests/telalead.c src/relogio.c -lm
"$DIR/t"
# The PC build of telalead.c is the no-op one.
cc -Isrc -Wall -Wextra -c -o "$DIR/s.o" src/telalead.c
# Glue: the swap measures, the subtitle clock reads ahead, both Android only.
grep -q 'telalead_antes_troca();' src/main.c || { echo "telalead: FAILED - swap not measured"; exit 1; }
grep -q 'agora += telalead_s();' src/player.c || { echo "telalead: FAILED - clock does not read ahead"; exit 1; }
echo "telalead glue: ok"
