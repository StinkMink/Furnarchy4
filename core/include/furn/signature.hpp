#pragma once
// Byte-pattern scanning with wildcards: "55 8B EC ?? ?? 56". Used to locate client internals
// without depending on an exact exe build (the 2.x design needed one memloc file per CRC).
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace furn {

class Pattern {
 public:
  [[nodiscard]] static std::optional<Pattern> parse(std::string_view text);
  [[nodiscard]] std::size_t size() const noexcept { return bytes_.size(); }
  [[nodiscard]] bool matches_at(std::span<const std::uint8_t> data, std::size_t pos) const noexcept;
  /// All match offsets in `data`.
  [[nodiscard]] std::vector<std::size_t> find_all(std::span<const std::uint8_t> data,
                                                  std::size_t limit = 16) const;

 private:
  std::vector<std::uint8_t> bytes_;
  std::vector<bool> wild_;
};

}  // namespace furn
