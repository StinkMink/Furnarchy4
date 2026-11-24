#!/usr/bin/env bash
# Builds the Windows release packages and the source zips. Usage: tools/package.sh <outdir> [baseline-dist-dir]
# Needs the clang/mingw toolchain described in tools/CROSS-BUILD-NOTES.md.
set -euo pipefail
SRC="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:?output directory}"
BUILD="${BUILD:-$(tr -d '[:space:]' < "$(dirname "$0")/build-number")}"   # bump tools/build-number for each delivered build (MAJOR.MINOR.FIX: second number only for a new module or major feature, third for fixes)

# Settings that can be overridden from the environment (the GitLab CI job sets them; the defaults are the layout of the original build machine).
#   PACKAGE_MODE  all (default): the four packages, built from the full source tree
#                 nocurses:      only Furnarchy4-win32-nocurses-<build>.zip and its checksum, for the public repository (no Curses, no DreamSeek)
#   FURN_TOOLCHAIN / FURN_TOOLCHAIN64  CMake toolchain files for the 32-bit programs and the 64-bit Furetro helper
#   W32 / W32NC / H64 / PKG            build and staging folders
MODE="${PACKAGE_MODE:-all}"
TOOLCHAIN="${FURN_TOOLCHAIN:-$SRC/tools/clang-mingw-i686.cmake}"
W32="${W32:-/tmp/w32}"; W32NC="${W32NC:-/tmp/w32nc}"; H64="${H64:-/tmp/h64}"; PKG="${PKG:-/tmp/pkg}"
mkdir -p "$OUT"
STRIP=${STRIP:-llvm-strip}

build() {  # <builddir> <curses ON|OFF>
  cmake -S "$SRC" -B "$1" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" -DFURN_BUILD_TESTS=OFF \
        -DCMAKE_BUILD_TYPE=Release -DFURN_ENABLE_CURSES="$2" -DFURN_WOLF_DEPS="${FURN_WOLF_DEPS:-/tmp/wdeps}" >/dev/null
  ninja -C "$1" >/dev/null
}

stage() {  # <builddir> <stagedir> <with_curses 0|1> <with_dreamseek 0|1>
  local B="$1" D="$2"
  rm -rf "$D"; mkdir -p "$D"
  cp -r "$SRC"/data/skins "$D"/skin                          # the skins and skin.ini (the widget skin comes with data/release below)
  cp "$SRC"/data/package/launch.ini "$D"/launch.ini          # minimize_to_tray=1 is on by default there
  cp -r "$SRC"/data/memlocs "$D"/memlocs
  mkdir -p "$D"/docs "$D"/data
  cp "$SRC"/docs/SKINS.md "$D"/docs/
  cp -r "$SRC"/data/release/* "$D"/ 2>/dev/null || true       # widget skin, amp settings, scripts, docs
  cp "$SRC"/THIRD_PARTY.md "$D"/THIRD-PARTY-NOTICES.txt      # library versions, and the GPL source offer for doomcore.dll / wolfcore.dll
  cp "$SRC"/SECURITY.md "$D"/SECURITY.txt                    # how to check a download, what modules can do, what is stored where
  mkdir -p "$D"/licenses
  cp "$SRC"/third_party/puredoom/LICENSE "$D"/licenses/puredoom-GPL-2.0.txt
  cp "$SRC"/third_party/wolf4sdl/license-gpl.txt "$D"/licenses/wolf4sdl-GPL.txt
  cp "$SRC"/third_party/wolf4sdl/license-id.txt "$D"/licenses/wolf4sdl-id-software.txt
  cp "$SRC"/third_party/gm/LICENSE-gm.txt "$D"/licenses/gamemonkey.txt
  rm -f "$D"/README.txt
  sed "s/@BUILD@/$BUILD/g" "$SRC"/data/package/version.txt > "$D"/version.txt
  python3 "$SRC"/tools/readme_html.py "$SRC"/data/package/README-PROXY.md "$D"/README-PROXY.html "$3" "$4"   # one formatted page, with Curses/DreamSeek text left out when they are not in the package
  for f in furnarchy4.exe furnarchy4-embed.exe furn4.dll; do cp "$B/bin/$f" "$D/"; done
  [ "$3" = 1 ] && cp "$B/bin/curses.exe" "$D/"
  mkdir -p "$D/modules"
  for m in "$B"/bin/modules/*/; do
    n=$(basename "$m")
    [ "$n" = dreamseek ] && [ "$4" = 0 ] && continue
    cp -r "$m" "$D/modules/$n"
    # icons and manifests come straight from the source tree, so a stale build directory can never ship old ones
    rm -f "$D/modules/$n"/*.tga
    cp "$SRC/modules/$n"/*.tga "$SRC/modules/$n/module.ini" "$SRC/modules/$n/version.txt" "$D/modules/$n/" 2>/dev/null || true
  done
  cp "$H64/furetro-helper64.exe" "$D/modules/furetro/"
  find "$D" \( -name '*.exe' -o -name '*.dll' \) -exec $STRIP --strip-unneeded {} + 2>/dev/null || true
  # checksum list per module, made last so it matches the final (stripped) files; Furnarchy compares against it when a module loads
  for m in "$D"/modules/*/; do
    (cd "$m" && find . -maxdepth 1 -type f \( -name '*.dll' -o -name '*.exe' \) -printf '%f\n' | sort | xargs -r sha256sum > module.sha256)
  done
}

zipdir() { (cd "$(dirname "$2")" && rm -f "$OUT/$1" && zip -qr "$OUT/$1" "$(basename "$2")"); }

if [ "$MODE" = all ]; then build "$W32" ON; fi
build "$W32NC" OFF
bash "$SRC/tools/build-helper64.sh" "$H64" >/dev/null   # the hidden 64-bit helper that runs 64-bit libretro cores

if [ "$MODE" = all ]; then
  stage "$W32"   "$PKG"/Furnarchy4-win32                         1 1
  zipdir Furnarchy4-win32-${BUILD}.zip                      "$PKG"/Furnarchy4-win32
fi
stage "$W32NC" "$PKG"/Furnarchy4-win32-nocurses                0 0
zipdir Furnarchy4-win32-nocurses-${BUILD}.zip             "$PKG"/Furnarchy4-win32-nocurses

if [ "$MODE" = nocurses ]; then
  (cd "$OUT" && sha256sum "Furnarchy4-win32-nocurses-${BUILD}.zip" > "Furnarchy4-win32-nocurses-${BUILD}.zip.sha256")
  (cd "$OUT" && sha256sum "Furnarchy4-win32-nocurses-${BUILD}.zip" > "SHA256SUMS-${BUILD}.txt")
  ls -la "$OUT"/Furnarchy4-win32-nocurses-${BUILD}.zip; cat "$OUT/SHA256SUMS-${BUILD}.txt"
  exit 0
fi

# Four packages in all: the full release and its source, and the release without Curses and DreamSeek and its source.
src() {  # <zipname> <with_curses> <with_dreamseek>
  local T="$PKG"/srcstage; rm -rf "$T"; mkdir -p "$T/furnarchy4"
  (cd "$SRC" && tar cf - --exclude=build --exclude='.git' .) | (cd "$T/furnarchy4" && tar xf -)
  if [ "$2" = 0 ]; then
    rm -f "$T"/furnarchy4/platform/win32/curses_window.* "$T"/furnarchy4/launcher/curses_main.cpp "$T"/furnarchy4/tests/test_curses*.cpp
    sed -i 's/option(FURN_ENABLE_CURSES \(.*\) ON)/option(FURN_ENABLE_CURSES \1 OFF)/' "$T"/furnarchy4/platform/win32/CMakeLists.txt
  fi
  if [ "$3" = 0 ]; then rm -rf "$T"/furnarchy4/modules/dreamseek "$T"/furnarchy4/tests/test_dreamseek.cpp; python3 "$SRC/tools/strip_optional.py" "$T/furnarchy4"; fi
  (cd "$T" && rm -f "$OUT/$1" && zip -qr "$OUT/$1" furnarchy4)
}
src Furnarchy4-source-${BUILD}.zip 1 1
src Furnarchy4-source-nocurses-${BUILD}.zip 0 0
ls -la "$OUT"/Furnarchy4-win32-${BUILD}.zip "$OUT"/Furnarchy4-win32-nocurses-${BUILD}.zip "$OUT"/Furnarchy4-source-${BUILD}.zip "$OUT"/Furnarchy4-source-nocurses-${BUILD}.zip

# Checksums, so a download can be compared with what was published (the zip for GitLab's built/ folder gets its own file beside it).
write_sums() {
  (cd "$OUT" && sha256sum "Furnarchy4-win32-nocurses-${BUILD}.zip" > "Furnarchy4-win32-nocurses-${BUILD}.zip.sha256")
  (cd "$OUT" && sha256sum Furnarchy4-*-${BUILD}.zip > "SHA256SUMS-${BUILD}.txt")
}

write_sums
cat "$OUT/SHA256SUMS-${BUILD}.txt"
