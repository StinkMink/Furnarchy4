#pragma once
// Starts Furcadia.exe suspended and arranges for furn4.dll to be loaded on the client's own main
// thread before its first instruction of real code runs (entry-point bootstrap stub).
#include <windows.h>

#include <filesystem>
#include <string>

namespace furn::win {

struct LaunchOptions {
  std::filesystem::path exe;        ///< Furcadia.exe
  std::filesystem::path dll;        ///< furn4.dll (absolute)
  std::wstring command_line;        ///< extra arguments, e.g. a character file
};

/// Returns 0 on success, or a Win32 error code. `error` receives a human-readable message.
DWORD launch_with_furnarchy(const LaunchOptions& opt, std::string* error);

/// Layout shared with the DLL's `furn_inject_ready` export.
struct InjectBlock {
  std::uint32_t entry_va;
  std::uint8_t original[5];
};

}  // namespace furn::win
