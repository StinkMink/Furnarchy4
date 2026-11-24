#pragma once
// Tiny INI reader used for module manifests, launch.ini and client memloc files.
// Grammar: `# comment`, `; comment`, `[section]`, `key=value`, optional "quotes".
// Keys and sections are case-insensitive. No exceptions; malformed lines are skipped.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace furn {

class IniFile {
 public:
  [[nodiscard]] static IniFile parse(std::string_view text);
  [[nodiscard]] static std::optional<IniFile> load(const std::filesystem::path& path);

  [[nodiscard]] std::optional<std::string> get(std::string_view key,
                                               std::string_view section = {}) const;
  [[nodiscard]] std::string get_or(std::string_view key, std::string_view fallback,
                                   std::string_view section = {}) const;
  /// Parses the value as hexadecimal (with or without 0x).
  [[nodiscard]] std::optional<std::uint32_t> get_hex(std::string_view key,
                                                     std::string_view section = {}) const;
  [[nodiscard]] std::optional<long> get_int(std::string_view key,
                                            std::string_view section = {}) const;
  [[nodiscard]] std::optional<bool> get_bool(std::string_view key,
                                             std::string_view section = {}) const;

  [[nodiscard]] std::size_t size() const noexcept { return values_.size(); }

 private:
  static std::string make_key(std::string_view section, std::string_view key);
  std::unordered_map<std::string, std::string> values_;
};

}  // namespace furn
