#!/bin/bash
# webOS 3.x ships SDL 2.0.4, which does not export SDL_CreateRGBSurfaceWithFormat
# (or its ...From twin, both SDL 2.0.5). A direct call links fine, then the
# loader kills the app the first time it runs ("symbol lookup error").
# Every caller must go through nv_superficie() in src/sdlcompat.h.
set -u
cd "$(dirname "$0")/.."
hits=$(grep -nE '\bSDL_CreateRGBSurfaceWithFormat(From)?[[:space:]]*\(' src/*.c src/*.h src/dts/*.c 2>/dev/null \
  | grep -v '^src/sdlcompat\.h:')
if [ -n "$hits" ]; then
  echo "Direct SDL 2.0.5 surface calls (crash on webOS 3.x, use nv_superficie from sdlcompat.h):"
  echo "$hits"
  exit 1
fi
echo "sdl204_direct_calls: ok"
