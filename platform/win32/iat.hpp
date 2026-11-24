#pragma once
// Import Address Table hooking by name or ordinal.
#include <windows.h>

#include <string_view>

namespace furn::win {

/// Replaces the import of `dll` (case-insensitive, e.g. "wsock32.dll") named `name` in `module`'s IAT.
/// Returns the previous function pointer, or nullptr if the import was not found.
void* hook_import(HMODULE module, std::string_view dll, std::string_view name, void* replacement);
/// Same, by ordinal.
void* hook_import_ordinal(HMODULE module, std::string_view dll, unsigned ordinal, void* replacement);

/// Replaces every IAT slot (in any imported DLL) currently holding `original` with `replacement`.
/// Useful for ordinal imports whose names are only known from the exporting DLL (e.g. OpenSSL).
/// Returns the number of slots patched.
int hook_import_by_value(HMODULE module, void* original, void* replacement);

}  // namespace furn::win
