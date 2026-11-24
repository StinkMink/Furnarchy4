#pragma once
// CRC-32 (IEEE 802.3, the same one zlib/PNG use). Furcadia builds are identified by
// the CRC32 of Furcadia.exe, matching the original Furnarchy's memlocs files.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace furn {

namespace detail {
consteval std::array<std::uint32_t, 256> make_crc32_table() {
  std::array<std::uint32_t, 256> table{};
  for (std::uint32_t i = 0; i < 256; ++i) {
    std::uint32_t c = i;
    for (int k = 0; k < 8; ++k) c = (c & 1U) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
    table[i] = c;
  }
  return table;
}
inline constexpr auto kCrc32Table = make_crc32_table();
}  // namespace detail

/// Incremental CRC-32.
class Crc32 {
 public:
  constexpr void update(std::span<const std::byte> data) noexcept {
    for (std::byte b : data)
      state_ = detail::kCrc32Table[(state_ ^ static_cast<std::uint8_t>(b)) & 0xFFU] ^ (state_ >> 8);
  }
  constexpr void update(std::string_view text) noexcept {
    for (char ch : text)
      state_ = detail::kCrc32Table[(state_ ^ static_cast<std::uint8_t>(ch)) & 0xFFU] ^ (state_ >> 8);
  }
  [[nodiscard]] constexpr std::uint32_t value() const noexcept { return ~state_; }

 private:
  std::uint32_t state_ = 0xFFFFFFFFU;
};

[[nodiscard]] constexpr std::uint32_t crc32(std::span<const std::byte> data) noexcept {
  Crc32 c;
  c.update(data);
  return c.value();
}
[[nodiscard]] constexpr std::uint32_t crc32(std::string_view text) noexcept {
  Crc32 c;
  c.update(text);
  return c.value();
}

}  // namespace furn
