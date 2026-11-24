#pragma once
// Small Windows helpers: UTF-8 <-> UTF-16, paths, logging.
#include <windows.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace furn::win {

[[nodiscard]] std::wstring widen(std::string_view utf8);
[[nodiscard]] std::string narrow(std::wstring_view wide);
/// Directory containing the given module (furn4.dll, or the exe when null).
[[nodiscard]] std::filesystem::path module_dir(HMODULE m);
/// Appends a line to <dir>/furnarchy.log and OutputDebugString.
void log(std::string_view line);
void set_log_dir(const std::filesystem::path& dir);
/// Latin-1 protocol text -> UTF-8 (for logs) .
[[nodiscard]] std::string latin1_to_utf8(std::string_view s);

}  // namespace furn::win
