#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
dir=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-proxy-conexoes.XXXXXX")
trap 'rm -rf "$dir"' EXIT
flags=()
if [ "${SANITIZE:-0}" = 1 ]; then flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer); fi
cc ${flags[@]+"${flags[@]}"} tests/proxyts_conexoes.c src/aes128.c src/clearkey.c src/mpd.c src/cenc_ts.c -Isrc \
  -o "$dir/teste" -O1 -g -Wall -Wextra -ffunction-sections -fdata-sections \
  $([ "$(uname -s)" = Darwin ] && echo -Wl,-dead_strip || echo -Wl,--gc-sections) -lpthread
"$dir/teste"
