#!/bin/sh
# Builds and runs the freestanding 32-bit stub test. Exit 77 (CTest "skipped") if -m32 is unavailable.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-/tmp/furn_x86exec}
CXX=${CXX:-g++}
$CXX -m32 -std=c++20 -O0 -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector \
  -nostdlib -nostdinc++ -static -fno-pic -no-pie -I "$HERE/shim" -I "$HERE/../../core/include" \
  "$HERE/x86_exec_test.cpp" -o "$OUT" 2>/dev/null || { echo "32-bit toolchain unavailable"; exit 77; }
"$OUT" || exit 1
