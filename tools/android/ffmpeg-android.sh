#!/usr/bin/env bash
# Compila o JNI de audio do FFmpeg (libffmpegJNI.so) para cada ABI pedida, a
# partir do ffmpeg_jni.cc do NuvioTV vendorizado em tools/android/ffmpeg-jni/
# (decodifica DTS/TrueHD/..., reencoda em AC3/E-AC3, reamostra o doador).
# As classes Java (FfmpegAudioRenderer/Decoder/Library) moram no app
# (android/app/src/main/java/androidx/media3/decoder/ffmpeg/): o AAR so leva
# jni/<abi>/libffmpegJNI.so, o AndroidManifest.xml e um classes.jar vazio.
# Uso: bash tools/android/ffmpeg-android.sh <aar de saida> [abi...]
set -euo pipefail
cd "$(dirname "$0")/../.."
RAIZ="$PWD"
SAIDA="${1:?passe o caminho do AAR de saida}"; shift
[[ "$SAIDA" = /* ]] || SAIDA="$RAIZ/$SAIDA"
if [ "$#" -gt 0 ]; then ABIS=("$@"); else ABIS=(arm64-v8a armeabi-v7a); fi
case "$(uname -s)" in
  Linux) HOST=linux-x86_64; SDK_DEFAULT="$HOME/Android/Sdk" ;;
  Darwin) HOST=darwin-x86_64; SDK_DEFAULT="$HOME/Library/Android/sdk" ;;
  *) echo "ffmpeg-android.sh: execute no Linux ou macOS com o NDK Android" >&2; exit 1 ;;
esac
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$SDK_DEFAULT}}"
NDK="${ANDROID_NDK_HOME:-$SDK/ndk/27.2.12479018}"
TC="$NDK/toolchains/llvm/prebuilt/$HOST"
CMAKE_SDK="$SDK/cmake/3.22.1/bin"
if [ -x "$CMAKE_SDK/cmake" ]; then CMAKE="$CMAKE_SDK/cmake"; NINJA="$CMAKE_SDK/ninja"; else CMAKE="$(command -v cmake)"; NINJA="$(command -v ninja)"; fi
[ -f "$NDK/source.properties" ] && [ -x "$TC/bin/clang" ] || { echo "ffmpeg-android.sh: NDK ausente" >&2; exit 1; }
CACHE="${NUVIO_ANDROID_CACHE:-$HOME/.cache/nuvio-android}"
FFMPEG_PIN=d388c347d41e4eb516dec05910551c5461e65615
JNI_SRC="$RAIZ/tools/android/ffmpeg-jni"
# A receita muda com este script, com o JNI vendorizado e com o NDK.
RECEITA=$( { cksum < "${BASH_SOURCE[0]}"; cat "$JNI_SRC/ffmpeg_jni.cc" "$JNI_SRC/CMakeLists.txt" | cksum; cksum < "$NDK/source.properties"; } | cksum | awk '{print $1}')
EST="$CACHE/media3-ffmpeg/$RECEITA"
FF="$CACHE/src/ffmpeg-$FFMPEG_PIN"
JOBS="${NUVIO_ANDROID_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)}"
mkdir -p "$CACHE/src" "$EST" "$(dirname "$SAIDA")"
# baixar <saida> <url> [url...]: cada endereco com espera crescente (o GitHub
# responde 429 a runners do CI em rajada); o proximo endereco e um espelho.
baixar() {
  local out="$1" u; shift
  for u in "$@"; do
    if curl -fsSL --retry 6 --retry-delay 10 --retry-max-time 240 --retry-all-errors "$u" -o "$out.part"; then
      mv "$out.part" "$out"; return 0
    fi
    echo "ffmpeg-android.sh: falhou $u, tentando o proximo" >&2
    sleep 20
  done
  rm -f "$out.part"; return 1
}
if [ ! -d "$FF" ]; then
  baixar "$CACHE/src/ffmpeg-$FFMPEG_PIN.tar.gz" "https://github.com/FFmpeg/FFmpeg/archive/$FFMPEG_PIN.tar.gz" \
    "https://codeload.github.com/FFmpeg/FFmpeg/tar.gz/$FFMPEG_PIN"
  tar xzf "$CACHE/src/ffmpeg-$FFMPEG_PIN.tar.gz" -C "$CACHE/src" && rm -f "$CACHE/src/ffmpeg-$FFMPEG_PIN.tar.gz"
  mv "$CACHE/src/FFmpeg-$FFMPEG_PIN" "$FF"
fi
# Os decoders de antes (Jellyfin) e os do NuvioTV; AC3/E-AC3 para reencodar.
DECODERS=(flac alac pcm_mulaw pcm_alaw mp3 aac ac3 eac3 dca mlp truehd
  opus vorbis pcm_u8 pcm_s16le pcm_s24le pcm_s32le pcm_f32le pcm_s16be pcm_s24be pcm_s32be)
COMUM=(--target-os=android --enable-static --disable-shared --disable-doc
  --disable-programs --disable-everything --disable-avdevice --disable-avformat
  --disable-swscale --disable-postproc --disable-avfilter --disable-symver
  --enable-swresample --enable-encoder=ac3,eac3
  --extra-ldexeflags=-pie --disable-v4l2-m2m --disable-vulkan
  --enable-pic --disable-autodetect)
for decoder in "${DECODERS[@]}"; do COMUM+=("--enable-decoder=$decoder"); done
# A interface que as classes do app (FfmpegLibrary, FfmpegAudioDecoder) chamam.
SIMBOLOS=(JNI_OnLoad
  Java_androidx_media3_decoder_ffmpeg_FfmpegLibrary_ffmpegGetVersion
  Java_androidx_media3_decoder_ffmpeg_FfmpegLibrary_ffmpegGetInputBufferPaddingSize
  Java_androidx_media3_decoder_ffmpeg_FfmpegLibrary_ffmpegHasDecoder
  Java_androidx_media3_decoder_ffmpeg_FfmpegLibrary_ffmpegHasEncoder
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_ffmpegInitialize
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_ffmpegDecode
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_ffmpegGetChannelCount
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_ffmpegGetSampleRate
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_ffmpegGetState
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_ffmpegGetOutputTimeUs
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_ffmpegGetExpectedTimeUs
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_ffmpegSetGapBase
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_ffmpegReset
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_ffmpegRelease)
AAR_ARGS=("$SAIDA" "$EST/lib")
for abi in "${ABIS[@]}"; do
  EXTRA_CFLAGS='-fPIC -D__BIONIC_NO_PAGE_SIZE_MACRO'
  EXTRA_LDFLAGS='-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384'
  FF_OPTS=("${COMUM[@]}")
  case "$abi" in
    arm64-v8a) ARCH=aarch64; CPU=armv8-a; TRIPLE=aarch64-linux-android21 ;;
    armeabi-v7a) ARCH=arm; CPU=armv7-a; TRIPLE=armv7a-linux-androideabi21
      EXTRA_CFLAGS="$EXTRA_CFLAGS -march=armv7-a -mfloat-abi=softfp"
      EXTRA_LDFLAGS="$EXTRA_LDFLAGS -Wl,--fix-cortex-a8" ;;
    x86_64) ARCH=x86_64; CPU=x86-64; TRIPLE=x86_64-linux-android21; FF_OPTS+=(--disable-asm) ;;
    *) echo "ffmpeg-android.sh: ABI desconhecida: $abi" >&2; exit 1 ;;
  esac
  AAR_ARGS+=("$abi")
  LIB="$EST/lib/$abi/libffmpegJNI.so"
  if [ ! -s "$LIB" ]; then
    echo "== FFmpeg JNI (NuvioTV) $abi, paginas 16 KB"
    mkdir -p "$EST/lib/$abi"
    (
      cd "$FF"
      [ ! -f ffbuild/config.mak ] || make distclean >/dev/null
      rm -rf "android-libs/$abi"
      ./configure --libdir="android-libs/$abi" --arch="$ARCH" --cpu="$CPU" \
        --cross-prefix="$TC/bin/$TRIPLE-" --cc="$TC/bin/$TRIPLE-clang" --cxx="$TC/bin/$TRIPLE-clang++" \
        --nm="$TC/bin/llvm-nm" --ar="$TC/bin/llvm-ar" \
        --ranlib="$TC/bin/llvm-ranlib" --strip="$TC/bin/llvm-strip" \
        --extra-cflags="$EXTRA_CFLAGS" --extra-ldflags="$EXTRA_LDFLAGS" \
        "${FF_OPTS[@]}"
      make -j"$JOBS"
      make install-libs
    ) > "$EST/ffmpeg-$abi.log" 2>&1 || { tail -50 "$EST/ffmpeg-$abi.log"; exit 1; }
    # O JNI compila logo depois do FFmpeg desta ABI: os cabecalhos gerados
    # (libavutil/avconfig.h, ffversion.h) sao os desta configuracao.
    B="$EST/build-$abi"
    rm -rf "$B"
    "$CMAKE" -S "$JNI_SRC" -B "$B" -G Ninja -DCMAKE_MAKE_PROGRAM="$NINJA" \
      -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
      -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-21 -DANDROID_STL=c++_static \
      -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON -DCMAKE_BUILD_TYPE=Release \
      -DFFMPEG_SOURCE_DIR="$FF" -DFFMPEG_BUILD_DIR="$FF/android-libs" \
      -DCMAKE_LIBRARY_OUTPUT_DIRECTORY="$B" \
      -DCMAKE_SHARED_LINKER_FLAGS='-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384' \
      > "$EST/jni-$abi.log" 2>&1 || { tail -40 "$EST/jni-$abi.log"; exit 1; }
    "$CMAKE" --build "$B" -j"$JOBS" >> "$EST/jni-$abi.log" 2>&1 || { tail -40 "$EST/jni-$abi.log"; exit 1; }
    cp "$B/libffmpegJNI.so" "$LIB"
    "$TC/bin/llvm-strip" --strip-unneeded "$LIB"
  fi
  # Cada simbolo que as classes do app chamam tem de estar exportado.
  "$TC/bin/llvm-nm" -D --defined-only "$LIB" | awk '{print $NF}' | sort > "$EST/lib/$abi/libffmpegJNI.symbols"
  for s in "${SIMBOLOS[@]}"; do
    grep -qx "$s" "$EST/lib/$abi/libffmpegJNI.symbols" || { echo "ffmpeg-android.sh: $abi sem $s" >&2; exit 1; }
  done
done
# AAR so com o JNI: AndroidManifest.xml, classes.jar vazio (e R.txt vazio) e jni/<abi>/.
python3 - "${AAR_ARGS[@]}" <<'PY'
import importlib.util
from pathlib import Path
import io, sys, zipfile
spec = importlib.util.spec_from_file_location('pages', 'tools/android-apk-pages.py')
pages = importlib.util.module_from_spec(spec); spec.loader.exec_module(pages)
output, libs = map(Path, sys.argv[1:3])
abis = sys.argv[3:]
if not abis:
    raise SystemExit('ffmpeg-android.sh: nenhuma ABI pedida')
FIXED = (1980, 1, 1, 0, 0, 0)   # entradas iguais a cada build (cache do Gradle)
def put(z, name, data):
    info = zipfile.ZipInfo(name, FIXED)
    info.compress_type = zipfile.ZIP_DEFLATED
    info.external_attr = 0o644 << 16
    z.writestr(info, data)
jar = io.BytesIO()
with zipfile.ZipFile(jar, 'w') as j:
    put(j, 'META-INF/MANIFEST.MF', b'Manifest-Version: 1.0\r\n\r\n')
manifest = (b'<?xml version="1.0" encoding="utf-8"?>\n'
            b'<manifest xmlns:android="http://schemas.android.com/apk/res/android"\n'
            b'    package="androidx.media3.decoder.ffmpeg.jni">\n'
            b'    <uses-sdk android:minSdkVersion="21" />\n'
            b'</manifest>\n')
temp = output.with_suffix('.aar.part')
with zipfile.ZipFile(temp, 'w') as dest:
    put(dest, 'AndroidManifest.xml', manifest)
    put(dest, 'classes.jar', jar.getvalue())
    put(dest, 'R.txt', b'')
    for abi in abis:
        data = (libs / abi / 'libffmpegJNI.so').read_bytes()
        if abi in pages.MACHINES:   # 64 bits: paginas de 16 KB (32 bits fica fora da regra)
            _, _, errors = pages.check_elf(data, abi)
            if errors:
                raise SystemExit(f'ffmpeg-android.sh: {abi}: {errors}')
        put(dest, f'jni/{abi}/libffmpegJNI.so', data)
temp.replace(output)
print(f'ffmpeg-android.sh: {output}, JNI: {", ".join(abis)}')
PY
