// Loads Windows' own DLLs and programs from the System32 folder by full path, never by bare name. A bare name is looked up in the
// application folder (the Furcadia folder) and the current directory before System32, so a planted urlmon.dll, d3d11.dll or
// powershell.exe there would otherwise be run by Furnarchy. Header-only; each module carries its own copy.
// (We do not call SetDefaultDllDirectories: it would apply to all of Furcadia and break DLLs it loads from its own folder.)
#pragma once
#include <windows.h>

#include <string>

namespace furn::sys {

/// "C:\Windows\System32" (SysWOW64 for a 32-bit process on 64-bit Windows), without a trailing backslash. Empty on failure.
inline std::wstring system_dir() {
  wchar_t buf[MAX_PATH + 2] = {};
  const UINT n = GetSystemDirectoryW(buf, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return {};
  std::wstring d(buf, n);
  while (!d.empty() && d.back() == L'\\') d.pop_back();
  return d;
}
inline std::string system_dir_a() {
  const std::wstring w = system_dir();
  std::string a;
  for (const wchar_t c : w) a += c < 0x80 ? static_cast<char>(c) : '?';  // the Windows folder is ASCII on every real install
  return a;
}

/// True for a plain file name (no folder part), which is all we accept here.
inline bool plain_name(const std::wstring& n) {
  return !n.empty() && n.find_first_of(L"\\/:") == std::wstring::npos;
}

/// Full path of a file directly inside System32 ("urlmon.dll"), or of a file in a sub-folder ("WindowsPowerShell\\v1.0\\powershell.exe").
inline std::wstring system_path(const std::wstring& relative) {
  const std::wstring d = system_dir();
  if (d.empty() || relative.empty() || relative.find(L"..") != std::wstring::npos || relative.find(L':') != std::wstring::npos) return {};
  return d + L"\\" + relative;
}
inline std::string system_path_a(const std::string& relative) {
  const std::wstring w = system_path(std::wstring(relative.begin(), relative.end()));
  std::string a;
  for (const wchar_t c : w) a += c < 0x80 ? static_cast<char>(c) : '?';
  return a;
}

/// LoadLibrary for a System32 DLL given by bare name. Returns null if it is not in System32.
/// `fallback_by_name` is only for DLLs that Windows supplies from the side-by-side store instead (gdiplus.dll); those are
/// "known DLLs", which Windows resolves itself without searching the application folder.
inline HMODULE load_system_library(const char* name, bool fallback_by_name = false) {
  if (!name) return nullptr;
  const std::wstring w(name, name + lstrlenA(name));
  if (plain_name(w)) {
    const std::wstring full = system_path(w);
    if (!full.empty()) {
      if (HMODULE m = LoadLibraryExW(full.c_str(), nullptr, 0)) return m;
    }
  }
  return fallback_by_name ? LoadLibraryA(name) : nullptr;
}

}  // namespace furn::sys
