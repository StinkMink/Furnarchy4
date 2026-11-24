#!/usr/bin/env bash
# Builds furetro-helper64.exe (the hidden 64-bit helper that runs 64-bit libretro cores) with the clang/mingw x86_64 cross toolchain in /tmp/tc.
# Usage: tools/build-helper64.sh <build-dir>      Output: <build-dir>/furetro-helper64.exe
# With Visual Studio instead:  cmake -S modules/furetro/helper64 -B build64 -A x64 && cmake --build build64 --config Release
set -e
B=${1:-/tmp/h64}
S=/tmp/tc/sysroot64/x86_64-w64-mingw32
TC64=${FURN_TOOLCHAIN64:-/tmp/tc/toolchain64.cmake}
# FURETRO_HELPER_LIBS overrides the C++ runtime libraries the helper links (the llvm-mingw toolchain needs none of the extra ones below)
LIBS=${FURETRO_HELPER_LIBS--lc++;-lc++abi;-lunwind;$S/lib/libgcc.a}
HERE=$(cd "$(dirname "$0")/.." && pwd)
cmake -S "$HERE/modules/furetro/helper64" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC64" -DCMAKE_BUILD_TYPE=Release \
  "-DFURETRO_EXTRA_LIBS=$LIBS" > "$B.log" 2>&1
cmake --build "$B" 2>&1 | tail -30
ls -la "$B/furetro-helper64.exe"
