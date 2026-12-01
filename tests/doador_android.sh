#!/bin/bash
# The Android donor engine (src/dts/doador_android.c) on the host: host FFmpeg
# in place of the APK's mini-FFmpeg, local files behind a stub of
# rede_baixar_trecho64_final, the player's hooks and packets played by the
# test (tests/doador_android.c). Needs the FFmpeg dev libraries, a JDK's jni.h
# and the ffmpeg CLI (fixtures: a file and a donor with text subtitles and a
# known audio offset, a PAL donor, a placeholder clip).
export TMPDIR="${TMPDIR:-/tmp}"
TMPDIR="${TMPDIR%/}"
set -eu
cd "$(dirname "$0")/.."
command -v ffmpeg >/dev/null || { echo "doador_android: the ffmpeg CLI is missing (apt-get install -y ffmpeg)" >&2; exit 1; }
pkg-config --exists libavformat libavcodec libswresample libavutil || { echo "doador_android: FFmpeg dev libraries missing" >&2; exit 1; }
JNI=""
for d in "${JAVA_HOME:-}" /usr/lib/jvm/*; do
  [ -n "$d" ] && [ -f "$d/include/jni.h" ] && { JNI="$d/include"; break; }
done
[ -n "$JNI" ] || { echo "doador_android: no JDK jni.h" >&2; exit 1; }
o=$(mktemp -d "$TMPDIR/nuvio-doador-android.XXXXXX")
trap 'rm -rf "$o"' EXIT

# ---- fixtures ----
# The audio: pink noise gated at random per 21 ms frame (dense, never periodic
# onsets: what the match correlates). The donor carries the same audio after
# 1.5 s of other noise (an intro the file lacks): file = donor - 1.5 s.
ff() { ffmpeg -nostdin -hide_banner -loglevel error -y "$@"; }
ff -f lavfi -i "anoisesrc=d=100:c=pink:r=48000:a=0.5:seed=7" -af "volume='if(lt(random(0),0.25),1,0.03)':eval=frame" -ac 2 "$o/base.wav"
ff -f lavfi -i "anoisesrc=d=1.5:c=white:r=48000:a=0.2:seed=9" -ac 2 "$o/intro.wav"
ff -i "$o/intro.wav" -i "$o/base.wav" -filter_complex "[0:a][1:a]concat=n=2:v=0:a=1" "$o/doador.wav"
python3 - "$o" <<'PY'
import sys, random
o = sys.argv[1]
random.seed(3)
t, linhas = 2.0, []
while t < 85:
    d = random.uniform(0.8, 2.5)
    linhas.append((t, t + d))
    t += d + random.uniform(0.3, 2.0)
def srt(nome, desl):
    def ts(x):
        ms = int(round(x * 1000)); return "%02d:%02d:%02d,%03d" % (ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)
    with open(nome, "w") as f:
        for i, (a, b) in enumerate(linhas):
            f.write("%d\n%s --> %s\nline %d\n\n" % (i + 1, ts(a + desl), ts(b + desl), i + 1))
srt(o + "/arq.srt", 0.0)
srt(o + "/doa.srt", 1.5)
PY
V="testsrc=size=160x90:rate=24000/1001"
# The file: MKV, eng AAC + jpn AC3, an English SRT.
ff -f lavfi -i "$V" -i "$o/base.wav" -i "$o/arq.srt" -t 90 -map 0:v -map 1:a -map 1:a -map 2:s -c:v mpeg4 -q:v 10 \
   -c:a:0 aac -b:a:0 128k -c:a:1 ac3 -b:a:1 192k -metadata:s:a:0 language=eng -metadata:s:a:1 language=jpn \
   -metadata:s:s:0 language=eng -c:s srt "$o/arquivo.mkv"
# The donor: MKV, eng AC3 + ita AAC, its subtitles 1.5 s later.
ff -f lavfi -i "$V" -i "$o/doador.wav" -i "$o/doa.srt" -t 91.5 -map 0:v -map 1:a -map 1:a -map 2:s -c:v mpeg4 -q:v 10 \
   -c:a:0 ac3 -b:a:0 192k -c:a:1 aac -b:a:1 96k -metadata:s:a:0 language=eng -metadata:s:a:1 language=ita \
   -metadata:s:s:0 language=eng -c:s srt "$o/doador.mkv"
# A PAL version: MP4 (track ids from tkhd), 25 fps, as long as the file at 25/23.976.
ff -f lavfi -i "testsrc=size=160x90:rate=25" -i "$o/base.wav" -t 86.3137 -map 0:v -map 1:a -c:v mpeg4 -q:v 10 -c:a aac \
   -metadata:s:a:0 language=fre "$o/pal.mp4"
# The debrid's placeholder clip (10 s; the test lowers DOA_CLIP_S to 30 s).
ff -f lavfi -i "$V" -i "$o/base.wav" -t 10 -map 0:v -map 1:a -c:v mpeg4 -c:a aac "$o/clip.mkv"

cc -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -fno-omit-frame-pointer \
  -DNV_ANDROID -DNV_MINI_FFMPEG -DNV_MINI_SWR -DNV_DOADOR_ANDROID_TEST -DDOA_CLIP_S=30 \
  -Isrc -I"$JNI" -I"$JNI/linux" $(pkg-config --cflags libavformat libavcodec libswresample libavutil) \
  tests/doador_android.c src/dts/doador_android.c \
  $(pkg-config --libs libavformat libavcodec libswresample libavutil) -pthread -lm -o "$o/t"
ASAN_OPTIONS=detect_leaks=0 "$o/t" "$o"
