#!/bin/bash
# The automatic intro skip must not fire on top of a seek the TV cannot take. Without the
# rule it fires 3 ms after "playing", the seek is refused with InvalidState, the
# player dies and the reconnect repeats it 3 of 3.
# The test calls the production rule (src/intro_skip_gate.h), not a copy of it.
#   bash tests/intro_skip_gate.sh
set -eu
cd "$(dirname "$0")/.."
DIR=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-intro-skip-gate.XXXXXX")
trap 'rm -rf "$DIR"' EXIT
# The seek-in-flight rule exists only in the Tizen 4/5 build (src/intro_skip_gate.h), so the
# first test sets that define. A second binary without it checks the 6+ answers (hold and
# one retry, no seek-in-flight rule).
cc -Isrc -DNV_TPK40 -O1 -Wall -Wextra -o "$DIR/test" tests/intro_skip_gate.c -lm
"$DIR/test"
cc -Isrc -O1 -Wall -Wextra -o "$DIR/test_6plus" tests/intro_skip_gate_6plus.c
"$DIR/test_6plus"

# The counter is process-wide, the hold is not. video_busca_falhas() only grows, so
# player_abrir must snapshot it rather than zero the seen value: zeroing made the
# first frame of every later episode look like a brand new refusal and held the skip
# for 2 s with nothing refused in that playback. The rule above cannot see this,
# because the bug is in how the caller computes refusalAgeMs.
if grep -qE 'skipRefusalsSeen = 0;' src/player.c; then
  echo "intro_skip_gate: FAILED - player_abrir zeroes the seen counter instead of snapshotting it"; exit 1
fi
grep -q 'skipRefusalsSeen = video_busca_falhas();' src/player.c || {
  echo "intro_skip_gate: FAILED - player_abrir does not snapshot video_busca_falhas()"; exit 1; }
grep -q 'if (skipRefusalSeen) refusalAgeMs' src/player.c || {
  echo "intro_skip_gate: FAILED - the hold is not gated on a refusal from this playback"; exit 1; }
grep -q 'intro_auto_marcar(skipLastType, 0.0);' src/player.c || {
  echo "intro_skip_gate: FAILED - a refused auto-skip seek does not clear the segment mark for retry"; exit 1; }
grep -q 'creditosAuto.buscaPendente = 0;' src/player.c || {
  echo "intro_skip_gate: FAILED - a refused auto-skip seek does not clear creditosAuto.buscaPendente"; exit 1; }
awk '/if \(!ehCanal\(\) && comVideo\) observeSkipRefusal\(\);/ { obs = NR } /!creditosAuto\.buscaPendente && canSkip\(\)/ { gate = NR } END { exit !(obs > 0 && gate > 0 && obs < gate) }' src/player.c || {
  echo "intro_skip_gate: FAILED - observeSkipRefusal() must run before !creditosAuto.buscaPendente && canSkip()"; exit 1; }
echo "intro_skip_gate call site: ok"

# LG (03/12/2026): the same retry runs on webOS, fed by video.c's give-up counter.
grep -q 'defined(NV_TPK) || defined(NV_WEBOS)' src/player.c && grep -q '#define PLR_PULO_REPETE 1' src/player.c || {
  echo "intro_skip_gate: FAILED - the retry is not switched on for webOS"; exit 1; }
[ "$(grep -c '^#ifdef PLR_PULO_REPETE' src/player.c)" = 5 ] || {
  echo "intro_skip_gate: FAILED - not every retry block uses PLR_PULO_REPETE"; exit 1; }
grep -q 'buscaDesistiu++;' src/video.c && grep -q 'unsigned video_busca_falhas(void) { return buscaDesistiu; }' src/video.c || {
  echo "intro_skip_gate: FAILED - webOS video.c does not count given-up seeks"; exit 1; }
echo "intro_skip_gate webOS: ok"
