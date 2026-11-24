#!/bin/sh
# Builds SDL2 and SDL2_mixer as static 32-bit Windows libraries for Wolfenstein 3D in the Furetro.
# Usage: tools/build_wolfdeps.sh <output dir>   (then configure with -DFURN_WOLF_DEPS=<output dir>)
set -e
OUT=${1:?output dir}
TC=${FURN_TOOLCHAIN:-$(cd "$(dirname "$0")" && pwd)/clang-mingw-i686.cmake}
mkdir -p "$OUT" && cd "$OUT"
[ -d SDL ] || git clone --depth 1 --branch release-2.30.x https://github.com/libsdl-org/SDL SDL
[ -d SDL_mixer ] || git clone --depth 1 --branch release-2.8.x https://github.com/libsdl-org/SDL_mixer SDL_mixer
cmake -S SDL -B sdl-build -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST=OFF \
  -DSDL_JOYSTICK=OFF -DSDL_HAPTIC=OFF -DSDL_SENSOR=OFF -DSDL_HIDAPI=OFF -DSDL_RENDER_D3D=OFF -DSDL_DIRECTX=OFF -DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF \
  -DSDL_VULKAN=OFF -DSDL_POWER=OFF -DCMAKE_INSTALL_PREFIX="$OUT/inst"
ninja -C sdl-build && (cd sdl-build && cmake --install .)
cmake -S SDL_mixer -B mix-build -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
  -DSDL2_DIR="$OUT/inst/lib/cmake/SDL2" -DCMAKE_PREFIX_PATH="$OUT/inst" -DSDL2MIXER_VENDORED=OFF -DSDL2MIXER_DEPS_SHARED=OFF -DSDL2MIXER_SAMPLES=OFF \
  -DSDL2MIXER_CMD=OFF -DSDL2MIXER_FLAC=OFF -DSDL2MIXER_MOD=OFF -DSDL2MIXER_MP3=OFF -DSDL2MIXER_MIDI=OFF -DSDL2MIXER_OPUS=OFF -DSDL2MIXER_VORBIS=OFF \
  -DSDL2MIXER_WAVE=ON -DSDL2MIXER_WAVPACK=OFF -DCMAKE_INSTALL_PREFIX="$OUT/inst"
ninja -C mix-build && (cd mix-build && cmake --install .)
