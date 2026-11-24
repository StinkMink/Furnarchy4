#pragma once
// A private, randomly named copy of an engine DLL (doomcore.dll / wolfcore.dll), made so every game gets a fresh copy of the engine's globals.
// The copy is created with CREATE_NEW (an existing file or link of the same name is never reused) under a 64-bit random name, and the file
// stays open without write/delete sharing until the library is loaded, so another program cannot swap it in between. Windows only.
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>

#include "furn/sys_load.hpp"

namespace mapview {

/// 64 random bits (the system's random generator when available, otherwise a mix of clocks and ids).
inline std::uint64_t random_u64() {
  std::uint64_t v = 0;
  using Fn = BOOLEAN(WINAPI*)(PVOID, ULONG);
  if (HMODULE m = furn::sys::load_system_library("advapi32.dll")) {
    if (auto fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(m, "SystemFunction036")))) {
      if (fn(&v, sizeof v)) return v;
    }
  }
  LARGE_INTEGER t{};
  QueryPerformanceCounter(&t);
  v = static_cast<std::uint64_t>(t.QuadPart) ^ (static_cast<std::uint64_t>(GetTickCount()) << 32) ^ (static_cast<std::uint64_t>(GetCurrentProcessId()) << 16) ^
      static_cast<std::uint64_t>(GetCurrentThreadId());
  v ^= v >> 33; v *= 0xff51afd7ed558ccdULL; v ^= v >> 33; v *= 0xc4ceb9fe1a85ec53ULL; v ^= v >> 33;  // splitmix-style scramble
  return v;
}

/// Copies `src` to <temp>\<prefix><random>.dll and loads it. On success returns the module and sets `copy` (delete it after FreeLibrary).
/// On failure returns null, sets `err` (src missing -> missing = true) and leaves no file behind.
inline HMODULE load_private_copy(const std::string& src, const char* prefix, std::string& copy, std::string& err, bool& missing) {
  missing = false;
  copy.clear();
  char tmp[MAX_PATH];
  const DWORD tn = GetTempPathA(MAX_PATH, tmp);
  if (tn == 0 || tn >= MAX_PATH) { err = "no temporary folder"; return nullptr; }
  HANDLE in = CreateFileA(src.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (in == INVALID_HANDLE_VALUE) { missing = true; err = "missing"; return nullptr; }
  HANDLE out = INVALID_HANDLE_VALUE;
  std::string path;
  for (int attempt = 0; attempt < 8 && out == INVALID_HANDLE_VALUE; ++attempt) {
    char name[48];
    snprintf(name, sizeof name, "%016llx.dll", static_cast<unsigned long long>(random_u64()));
    path = std::string(tmp) + prefix + name;
    // FILE_SHARE_READ only: nobody can write to or delete the copy while this handle is open.
    out = CreateFileA(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr);
  }
  if (out == INVALID_HANDLE_VALUE) { CloseHandle(in); err = "could not create a temporary copy (error " + std::to_string(GetLastError()) + ")"; return nullptr; }
  bool ok = true;
  char buf[65536];
  for (;;) {
    DWORD got = 0;
    if (!ReadFile(in, buf, sizeof buf, &got, nullptr)) { ok = false; break; }
    if (got == 0) break;
    DWORD put = 0;
    if (!WriteFile(out, buf, got, &put, nullptr) || put != got) { ok = false; break; }
  }
  CloseHandle(in);
  if (!ok) { CloseHandle(out); DeleteFileA(path.c_str()); err = "could not write the temporary copy"; return nullptr; }
  FlushFileBuffers(out);
  HMODULE m = LoadLibraryA(path.c_str());  // our own handle is still open: the file cannot change under the loader
  const DWORD le = GetLastError();
  CloseHandle(out);
  if (!m) { DeleteFileA(path.c_str()); err = "error " + std::to_string(le); return nullptr; }
  copy = path;
  return m;
}

}  // namespace mapview
