#!/usr/bin/env bash
# Android audio output row: options, export, migration (tests/ajustes_saida_android.c).
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
read -r -a flags <<< "$(pkg-config --cflags --libs sdl2)"
sources=()
for s in src/*.c src/dts/*.c; do
  case "$s" in src/main.c|src/ajustes.c) continue;; esac
  sources+=("$s")
done
for variant in "" -DSAIDA_ANDROID; do
  cc -std=gnu11 -D_GNU_SOURCE -O0 -g -ffunction-sections -fdata-sections -Isrc $variant "${sources[@]}" \
    tests/ajustes_saida_android.c "${flags[@]}" -lSDL2_image -lSDL2_ttf -lz -lGL \
    -ldl -pthread -lm -Wl,--gc-sections -w -o "$tmp/test"
  NUVIO_DADOS="$tmp" "$tmp/test" | grep -v '^\['
done
