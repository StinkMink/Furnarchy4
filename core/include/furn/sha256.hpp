#pragma once
// SHA-256 (FIPS 180-4), small and dependency-free. Used to check module files against the checksum list shipped with a release.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace furn {

class Sha256 {
 public:
  Sha256();
  void update(const void* data, std::size_t n);
  [[nodiscard]] std::string hex();  ///< Lower-case hex digest; the object cannot be reused afterwards.
 private:
  void block(const std::uint8_t* p);
  std::uint32_t h_[8];
  std::uint8_t buf_[64];
  std::size_t buf_len_ = 0;
  std::uint64_t total_ = 0;
};

[[nodiscard]] std::string sha256_hex(std::string_view data);
/// Hex digest of a file, or "" if it cannot be read.
[[nodiscard]] std::string sha256_file(const std::filesystem::path& p);

}  // namespace furn
