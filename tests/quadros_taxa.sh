#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
dir=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-quadros_taxa.XXXXXX")
trap 'rm -rf "$dir"' EXIT
for platform in desktop android; do
  flags=()
  if [ "$platform" = android ]; then flags+=(-DNV_ANDROID); fi
  cc -O1 -ffunction-sections -fdata-sections -Wl,-dead_strip \
    -Isrc -I/opt/homebrew/include -I/opt/homebrew/include/SDL2 \
    -Wno-deprecated-declarations -Wno-macro-redefined \
    "${flags[@]}" tests/quadros_taxa.c -o "$dir/$platform"
  "$dir/$platform"
done

