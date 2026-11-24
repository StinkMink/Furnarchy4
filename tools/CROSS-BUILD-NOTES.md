# Cross-building the Windows binaries on Linux (how the shipped binaries were made)

No MSVC/mingw packages were available, so the toolchain was assembled from source:
1. mingw-w64 headers + CRT (`--host=i686-w64-mingw32 --with-default-msvcrt=ucrt`) built with clang-18/lld.
2. LLVM 18.1.8 runtimes: libunwind, libc++abi, libc++ (static, Win32 threads API).
3. compiler-rt builtins for i686-w64-mingw32 (also installed as libgcc.a / libgcc_eh.a stand-ins).
4. A tiny shim defining `_sscanf_l` (needed by libc++'s locale code against this CRT).
Then: `cmake -S . -B out -G Ninja -DCMAKE_TOOLCHAIN_FILE=tools/clang-mingw-i686.cmake -DFURN_BUILD_TESTS=OFF`.
The result links the C++ runtime statically; it still needs the Universal CRT (built in on Windows 10/11).
The recommended build on Windows remains `cmake --preset msvc-x86`.


## 64-bit helper (furetro-helper64.exe)
The hidden helper that runs 64-bit libretro cores needs an x86_64 mingw sysroot next to the i686 one: mingw-w64 headers (copied), the CRT built with
`--host=x86_64-w64-mingw32 --enable-lib64`, compiler-rt builtins and libc++/libc++abi/libunwind built for `x86_64-w64-mingw32` into
`/tmp/tc/sysroot64/x86_64-w64-mingw32`, plus `/tmp/tc/toolchain64.cmake` (same layout as the i686 file; `libgcc.a` is the builtins archive with the
`_sscanf_l` shim added). Then `tools/build-helper64.sh /tmp/h64` builds the helper, and `tools/package.sh` copies it to `modules/furetro/`. With Visual Studio:
`cmake -S modules/furetro/helper64 -B build64 -A x64 && cmake --build build64 --config Release`.
