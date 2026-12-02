#!/bin/bash
# No TV: Tizen 4/5 holds a seek sent before the first frame (#18) and sends it
# when the clock moves, or 8 s after playback began; the resume seek is not held.
# Runs video_tpk.c built as NV_TPK40 against a fake host (same set as
# tpk-escolha.sh). Costs ~9 s of real clock.
set -eu
cd "$(dirname "$0")/.."
SDL="-I/opt/homebrew/include $(sdl2-config --cflags) $(sdl2-config --libs)"
cc -O1 -g -Wall -DNV_TPK -DNV_TPK40 -Isrc tests/tpk40-busca-presa.c src/video_tpk.c src/tpk45.c tests/tbburn_stub.c src/mkvfix.c -DNV_MKVFIX_SEM_REDE src/vazao.c src/velocidade.c src/faixasmkv.c src/audioinfo.c src/audioescolha.c src/mkv.c src/capmkv.c src/audioext.c src/dts/doador_tpk.c tests/capmkv_stub.c tests/dts_tpk_stub.c -lpthread $SDL -o "${TMPDIR:-/tmp}/nuvio-tpk40-busca-presa"
"${TMPDIR:-/tmp}/nuvio-tpk40-busca-presa"
