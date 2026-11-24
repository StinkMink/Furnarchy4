#pragma once
// Checks a module's files against the checksum list that ships with a release (module.sha256 inside the module folder, one
// "<sha256>  <file>" line per file, written by tools/package.sh after the DLLs are final). Warn-only by default; launch.ini's
// strict_modules=1 refuses anything that is not Verified or Trusted.
#include <filesystem>
#include <string>

namespace furn {

enum class ModuleTrust {
  Verified,  ///< every listed file matches the release checksums
  Trusted,   ///< not in a release list, but the user approved this exact file (@modtrust)
  Unlisted,  ///< no checksum list, or the module DLL is not on it (a module you added or built yourself)
  Modified   ///< a listed file does not match: changed since the release
};

struct ModuleCheck {
  ModuleTrust trust = ModuleTrust::Unlisted;
  std::string file;    ///< the file that decided it
  std::string sha256;  ///< hash of the module DLL ("" if unreadable)
};

[[nodiscard]] ModuleCheck verify_module(const std::filesystem::path& folder, const std::string& dll, const std::filesystem::path& trusted_list);
/// Records the module DLL's current hash in the user's trusted list. Returns false if the DLL cannot be read or the list cannot be written.
bool trust_module(const std::filesystem::path& folder, const std::string& dll, const std::filesystem::path& trusted_list);
[[nodiscard]] const char* describe(ModuleTrust t);

}  // namespace furn
