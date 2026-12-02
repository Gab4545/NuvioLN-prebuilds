#!/bin/bash
# Verify the scan picks the playhead's cluster first in instant-first mode.
# Includes src/mkvass.c to reach static proximoVarre and checks, with the
# preprocessor, that the mouth is on in every build and the seal falls back.
#   bash tests/mkvass_boca_ordem.sh
set -eu
cd "$(dirname "$0")/.."
DIR=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-boca-ordem.XXXXXX")
trap 'rm -rf "$DIR"' EXIT
# -lm: llround comes from tempoSrt/tempoAss.
# -lz: mkvass.c inflates compressed subtitle blocks (inflarBloco).
# -DNV_TPK -include src/tpk.h is what the real build does (tools/tpk.sh:207), and
# it is not cosmetic: NV_TPK40 makes rede.c call nv_tpk40_etapa, and tpk.h only
# declares it when both NV_TPK and NV_TPK40 are set.
# -DMKVASS_CONTAR_PONTOS: the search counter exists only in test builds.
cc -Isrc -I/usr/include/SDL2 -O1 -Wall -Wno-deprecated-declarations \
  -DMKVASS_RANGES_POR_SEG=1000 -DMKVASS_CONTAR_PONTOS -DNV_TPK -DNV_TPK40 -include src/tpk.h \
  tests/mkvass_boca_ordem.c src/fontefamilias.c src/imgsub.c src/pgs.c \
  src/legenda.c src/asssinais.c tests/mkvass_i18n.c src/assrender.c src/assperf.c \
  src/rede.c src/redeurl.c src/dados.c src/mkv.c \
  -o "$DIR/test" -lpthread -lm -lz
mkdir "$DIR/dados"
NUVIO_DADOS="$DIR/dados" "$DIR/test"

# THE MOUTH IS ON IN EVERY BUILD (#20 fix-up): the line that turns it on must be
# in the 4/5 build and in the 6+ build alike. varrerLaco itself needs a live
# collector and network, so this is the honest proof rather than a loop that
# cannot be driven here. `|| true`: grep -c exits 1 on zero matches.
n40=$(cc -Isrc -DNV_TPK -DNV_TPK40 -include src/tpk.h -E src/mkvass.c 2>/dev/null | grep -c 'int boca = !f->bocaSelada' || true)
n6=$(cc -Isrc -DNV_TPK -include src/tpk.h -E src/mkvass.c 2>/dev/null | grep -c 'int boca = !f->bocaSelada' || true)
printf "  mouth: on with NV_TPK40=%s, without=%s\n" "$n40" "$n6"
[ "$n40" = 1 ] || { echo "mkvass_boca_ordem: FAILED - the mouth is missing from the 4/5 build"; exit 1; }
[ "$n6" = 1 ] || { echo "mkvass_boca_ordem: FAILED - the mouth is missing from the 6+ build"; exit 1; }
# The counter must not ship: no pontosLidos in a build without the test macro.
nc=$(cc -Isrc -DNV_TPK -include src/tpk.h -E src/mkvass.c 2>/dev/null | grep -c 'pontosLidos' || true)
[ "$nc" = 0 ] || { echo "mkvass_boca_ordem: FAILED - the test counter is in the shipped build"; exit 1; }
# THE SEAL MUST MOVE THE MARK AND FALL BACK IN THE SAME PASS. Without it the mouth
# reopened on the next iteration, found -1 again and slept 250 ms, so the normal scan
# never got a turn: measured 10 of 10 idle passes between 6.0 and 8.25 s with chunks
# 21 to 99 unread.
nfb=$(cc -Isrc -DNV_TPK -include src/tpk.h -E src/mkvass.c 2>/dev/null | grep -c 'f->bocaPos = pos' || true)
nsm=$(cc -Isrc -DNV_TPK -include src/tpk.h -E src/mkvass.c 2>/dev/null | grep -c 'i = proximoVarre(f, pos, 0)' || true)
# Two sites move the mark: the successful scan and the fallback.
printf "  fallback: mark-move sites=%s, normal scan re-queried=%s\n" "$nfb" "$nsm"
[ "$nfb" -ge 2 ] || { echo "mkvass_boca_ordem: FAILED - the fallback does not move the mark"; exit 1; }
[ "$nsm" = 1 ] || { echo "mkvass_boca_ordem: FAILED - sealing does not fall back to the normal scan"; exit 1; }
echo "mkvass_boca_ordem gate: ok"
