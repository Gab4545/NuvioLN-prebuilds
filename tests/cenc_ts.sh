#!/bin/bash
# ClearKey (CNC Verse JioTV+, 05/12): src/cenc_ts.c and the Live TV proxy over a
# CENC fMP4 HLS made by tests/cenc_fixture.py (video and audio in separate
# renditions, one KID each, as the add-on's converter serves them).
# Needs ffmpeg/ffprobe, curl, python3 with `cryptography`, and an FFmpeg 7.1
# prefix with the mov demuxer and the mpegts muxer in NUVIO_DTS_ROOT (the .tpk
# and LG sets: tools/build-dts-ffmpeg.sh with NUVIO_DTS_HOST=1 NUVIO_WEBOS_HLS=1).
set -euo pipefail
export TMPDIR="${TMPDIR:-/tmp}"
TMPDIR="${TMPDIR%/}"
cd "$(dirname "$0")/.."
prefix=${NUVIO_DTS_ROOT:-/tmp/nuvio-dts-host}
for c in ffmpeg ffprobe curl python3; do command -v $c >/dev/null || { echo "sem $c: pulado"; exit 0; }; done
python3 -c 'import cryptography' 2>/dev/null || { echo "sem python3 cryptography: pulado"; exit 0; }
[ -f "$prefix/include/libavformat/avformat.h" ] || { echo "sem FFmpeg em $prefix: pulado"; exit 0; }
M=$(mktemp -d "$TMPDIR/nuvio-cencts.XXXXXX")
srv=''
trap 'if [ -n "$srv" ]; then kill "$srv" 2>/dev/null || true; fi; rm -rf "$M"' EXIT
KV=3c78887036795a119afaab68e94818d5; CV=00112233445566778899aabbccddeeff
KA=8dfc8dae041853e2ba021f0c4f014dc8; CA=ffeeddccbbaa99887766554433221100
ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -t 12 -c:v libx264 -preset ultrafast \
  -g 100 -keyint_min 100 -sc_threshold 0 -an -movflags frag_keyframe+empty_moov+default_base_moof -f mp4 "$M/vc.mp4"
ffmpeg -loglevel error -y -f lavfi -i sine=frequency=440:sample_rate=48000 -t 12 -c:a aac -b:a 128k \
  -movflags frag_keyframe+empty_moov+default_base_moof -frag_duration 4000000 -f mp4 "$M/ac.mp4"
python3 -I tests/cenc_fixture.py "$M/vc.mp4" "$M/srv/v" $KV $CV 4
python3 -I tests/cenc_fixture.py "$M/ac.mp4" "$M/srv/a" $KA $CA 4
# The fixture itself, checked by ffmpeg alone: plays with the key, garbage without.
ffmpeg -v error -decryption_key $CV -i "$M/srv/v/inteiro.mp4" -f null - > "$M/f.txt" 2>&1
[ ! -s "$M/f.txt" ] || { echo "FALHOU fixture de video nao decifra com a chave"; cat "$M/f.txt" | head; exit 1; }
ffmpeg -v error -i "$M/srv/v/inteiro.mp4" -f null - > "$M/f.txt" 2>&1 || true
[ -s "$M/f.txt" ] || { echo "FALHOU fixture de video toca sem a chave (nao esta cifrada)"; exit 1; }
# Live: the same lists without ENDLIST, and a master with the audio rendition apart.
for t in v a; do sed -i '/#EXT-X-ENDLIST/d' "$M/srv/$t/media.m3u8"; done
cat > "$M/srv/master.m3u8" <<'EOF'
#EXTM3U
#EXT-X-VERSION:6
#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="aud",NAME="hi",LANGUAGE="hi",DEFAULT=YES,AUTOSELECT=YES,URI="a/media.m3u8"
#EXT-X-STREAM-INF:BANDWIDTH=1200000,RESOLUTION=640x360,CODECS="avc1.64001e,mp4a.40.2",AUDIO="aud"
v/media.m3u8
EOF
flags=(-std=gnu11 -O1 -g -Wall -Wextra -DNV_DTS_FFMPEG -Isrc -I"$prefix/include")
libs=(-L"$prefix/lib" -lavformat -lavcodec -lswresample -lavutil -lz -lm -lpthread)
if [ "${SANITIZE:-0}" = 1 ]; then flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer); fi

# 1. cenc_ts.c alone: every segment of both renditions -> one TS.
cc "${flags[@]}" -Werror tests/cenc_ts.c src/cenc_ts.c src/clearkey.c "${libs[@]}" -o "$M/cenc"
url="http://x/d/master.m3u8?d=y&clearkey=$KV:$CV,$KA:$CA&h_User-Agent=a"
"$M/cenc" "$M/srv/v" "$M/srv/a" "$url" "$M/todo.ts" > "$M/cenc.txt" 2>/dev/null
cat "$M/cenc.txt"
grep -q "video h264 640x360 (trilha 0, kid=3c788870 chave ok) | audio aac 48000 Hz 1ch (trilha 1, kid=8dfc8dae chave ok)" "$M/cenc.txt" \
  && echo "ok  cenc_ts: KID de cada trilha achado na tabela" || { echo "FALHOU cenc_ts: descricao"; exit 1; }
grep -q "cifrados=0 fora_de_ordem=0 erro=$" "$M/cenc.txt" && echo "ok  cenc_ts: nenhum pacote cifrado ou fora de ordem" \
  || { echo "FALHOU cenc_ts: contadores"; exit 1; }
[ "$(ffprobe -v error -show_entries stream=codec_name -of csv=p=0 "$M/todo.ts" | sort -u | xargs)" = "aac h264" ] \
  && echo "ok  cenc_ts: TS com h264 + aac" || { echo "FALHOU cenc_ts: faixas"; exit 1; }
d=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$M/todo.ts")
awk -v d="$d" 'BEGIN { exit !(d > 11.5 && d < 12.5) }' && echo "ok  cenc_ts: 12 s de TS (dur $d)" || { echo "FALHOU cenc_ts: duracao $d"; exit 1; }
ffmpeg -v error -i "$M/todo.ts" -f null - > "$M/dec.txt" 2>&1
[ ! -s "$M/dec.txt" ] && echo "ok  cenc_ts: video e audio decodificam sem erro (decifrados)" \
  || { echo "FALHOU cenc_ts: erros ao decodificar"; head -5 "$M/dec.txt"; exit 1; }
# Wrong key for the video KID: muxed, but the decoder sees garbage.
"$M/cenc" "$M/srv/v" - "http://x/?clearkey=$KV:$CA" "$M/errado.ts" > /dev/null 2>&1
ffmpeg -v error -i "$M/errado.ts" -f null - > "$M/dec.txt" 2>&1 || true
[ -s "$M/dec.txt" ] && echo "ok  cenc_ts: chave errada nao decodifica (o teste distingue)" || { echo "FALHOU cenc_ts: chave errada decodificou"; exit 1; }
# No key for a KID: the encrypted packets are dropped and counted, not muxed.
"$M/cenc" "$M/srv/v" "$M/srv/a" "http://x/?clearkey=$KV:$CV,11111111111111111111111111111111:$CA" "$M/sem.ts" > "$M/sem.txt" 2>/dev/null
grep -q "SEM CHAVE" "$M/sem.txt" && grep -q "cifrados=[1-9]" "$M/sem.txt" \
  && echo "ok  cenc_ts: KID sem chave vira log e contagem, nao lixo" || { echo "FALHOU cenc_ts: KID sem chave"; cat "$M/sem.txt"; exit 1; }

# The same segments as a DASH MPD (the add-on's next version sends the .mpd).
cat > "$M/srv/live.mpd" <<'MPD'
<?xml version="1.0" encoding="utf-8"?>
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" xmlns:cenc="urn:mpeg:cenc:2013" type="static" mediaPresentationDuration="PT12S">
 <Period start="PT0S">
  <AdaptationSet mimeType="video/mp4" contentType="video">
   <BaseURL>v/</BaseURL>
   <ContentProtection schemeIdUri="urn:mpeg:dash:mp4protection:2011" value="cenc"/>
   <SegmentTemplate timescale="1000" startNumber="0" initialization="init.mp4" media="seg$Number$.m4s">
    <SegmentTimeline><S t="0" d="4000" r="2"/></SegmentTimeline>
   </SegmentTemplate>
   <Representation id="v1" bandwidth="500000" height="360" codecs="avc1.64001e"/>
  </AdaptationSet>
  <AdaptationSet mimeType="audio/mp4" lang="hi">
   <BaseURL>a/</BaseURL>
   <SegmentTemplate timescale="1000" startNumber="0" initialization="init.mp4" media="seg$Number$.m4s">
    <SegmentTimeline><S t="0" d="4000" r="2"/></SegmentTimeline>
   </SegmentTemplate>
   <Representation id="a1" bandwidth="64000" codecs="mp4a.40.2"/>
  </AdaptationSet>
 </Period>
</MPD>
MPD

# 2. The proxy end to end (master -> variant + audio, init, segments; then DASH).
port=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
python3 -m http.server "$port" --bind 127.0.0.1 --directory "$M/srv" > /dev/null 2>&1 & srv=$!
sleep 0.7
cc "${flags[@]}" -ffunction-sections -fdata-sections -Wl,--gc-sections -Wno-deprecated-declarations \
  src/rede.c src/redeurl.c src/stream_parse.c src/cachemarca.c src/dobra.c src/fontefiltro.c src/linguas.c src/js.c \
  src/badges.c src/aes128.c src/clearkey.c src/mpd.c src/cenc_ts.c tests/proxyts_clearkey.c -DNV_FONTECAB_TESTE \
  -I/usr/include/SDL2 -I/opt/homebrew/include -I/opt/homebrew/include/SDL2 -L/opt/homebrew/lib -lSDL2 "${libs[@]}" -o "$M/proxy"
"$M/proxy" "http://127.0.0.1:$port" "$M" | tee "$M/proxy.txt" | grep -E "^(ok|FALHOU)|clearkey|EXT-X-KEY|dash" || true
grep -q "tudo ok" "$M/proxy.txt" || { echo "FALHOU proxy"; exit 1; }
[ "$(ffprobe -v error -show_entries stream=codec_name -of csv=p=0 "$M/proxy.ts" | sort -u | xargs)" = "aac h264" ] \
  && echo "ok  proxy: TS com h264 + aac" || { echo "FALHOU proxy: faixas"; exit 1; }
ffmpeg -v error -i "$M/proxy.ts" -f null - > "$M/dec.txt" 2>&1
[ ! -s "$M/dec.txt" ] && echo "ok  proxy: o TS entregue decodifica sem erro" || { echo "FALHOU proxy: erros ao decodificar"; head -5 "$M/dec.txt"; exit 1; }
# 4 s segments: the first round (3 of each track) passes the mpegts muxer's 10 s
# interleave window. The TS must still carry audio beside its video, not later.
for f in proxy.ts dash.ts; do
  a=$(ffprobe -v error -show_entries packet=codec_type,dts_time -of csv=p=0 "$M/$f" |
      awk -F, '$1=="video"&&$2>v{v=$2} $1=="audio"&&v-$2>m{m=v-$2} END{print m+0}')
  awk -v a="$a" 'BEGIN { exit !(a < 1.5) }' && echo "ok  proxy $f: audio intercalado com o video (video a frente ${a}s)" \
    || { echo "FALHOU proxy $f: video ${a}s a frente do audio no TS"; exit 1; }
done
[ "$(ffprobe -v error -show_entries stream=codec_name -of csv=p=0 "$M/dash.ts" | sort -u | xargs)" = "aac h264" ] \
  && echo "ok  proxy dash: TS com h264 + aac" || { echo "FALHOU proxy dash: faixas"; exit 1; }
ffmpeg -v error -i "$M/dash.ts" -f null - > "$M/dec.txt" 2>&1
[ ! -s "$M/dec.txt" ] && echo "ok  proxy dash: o TS entregue decodifica sem erro" || { echo "FALHOU proxy dash: erros ao decodificar"; head -5 "$M/dec.txt"; exit 1; }
grep -q "dash: video avc1.64001e" "$M/proxy.txt" && grep -q "do addon (behaviorHints)" "$M/proxy.txt" \
  && echo "ok  proxy dash: log descreve o MPD e a origem das chaves" || { echo "FALHOU proxy dash: log"; exit 1; }
! grep -q "00112233445566778899aabbccddeeff\|ffeeddccbbaa99887766554433221100" "$M/proxy.txt" \
  && echo "ok  proxy: nenhuma chave no log" || { echo "FALHOU proxy: chave no log"; exit 1; }
echo "cenc_ts: tudo ok"
