#!/bin/bash
# Subtitle texture atlas: the batched draw (gfx_lote_*) vs gfx_rect per image,
# real GLES2. Linux with Mesa EGL (no window: a pbuffer, software rasterizer);
# no TV or network. Only gfx.c is built; the few app calls it reaches are
# stubbed in tests/gfx_lote.c with their defaults.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/nuvio-gfx-lote.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/inc/SDL2"
# gfx.c includes SDL_image only for the art loader, which this test never calls.
cat > "$tmp/inc/SDL2/SDL_image.h" <<'EOF'
#include <SDL2/SDL.h>
SDL_Surface *IMG_Load_RW(SDL_RWops *src, int freesrc);
SDL_Surface *IMG_Load(const char *file);
EOF
cc tests/gfx_lote.c -Isrc -I"$tmp/inc" $(pkg-config --cflags sdl2 | sed 's#/SDL2##') -o "$tmp/teste" -O1 -g \
  $(pkg-config --libs egl glesv2 sdl2) -lm -Wno-deprecated-declarations
# softpipe, not llvmpipe: llvmpipe draws gfx_rect's simple GFX_MARCA shader on an
# 8-bit fixed-point fast path (single pixels off by up to 25/255 against any
# other shader), so only the reference rasterizer compares the two paths.
EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=softpipe "$tmp/teste"
