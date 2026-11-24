#pragma once
// Read-only view of a 32-bit PE image, either as a file on disk (raw layout) or as a loaded
// module in memory (section layout). Used to find code by signature without Windows APIs.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace furn {

struct PeSection {
  std::string name;
  std::uint32_t rva = 0;
  std::uint32_t virtual_size = 0;
  std::uint32_t raw_offset = 0;
  std::uint32_t raw_size = 0;
  std::uint32_t characteristics = 0;
  [[nodiscard]] bool executable() const noexcept { return (characteristics & 0x20000000u) != 0; }
};

class PeImage {
 public:
  /// Parses a PE32 file image held in memory (as read from disk). Returns nullopt if malformed
  /// or not PE32/x86.
  [[nodiscard]] static std::optional<PeImage> from_file_bytes(std::vector<std::uint8_t> bytes,
                                                              std::string* error = nullptr);
  [[nodiscard]] static std::optional<PeImage> load(const std::filesystem::path& path,
                                                   std::string* error = nullptr);

  [[nodiscard]] std::uint32_t image_base() const noexcept { return image_base_; }
  [[nodiscard]] std::uint32_t timestamp() const noexcept { return timestamp_; }
  [[nodiscard]] std::uint32_t entry_rva() const noexcept { return entry_rva_; }
  [[nodiscard]] const std::vector<PeSection>& sections() const noexcept { return sections_; }
  [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept { return bytes_; }

  /// Bytes of a section as stored in the file (clamped to the file size).
  [[nodiscard]] std::span<const std::uint8_t> section_data(const PeSection& s) const noexcept;
  /// Virtual address -> file offset (nullopt if not backed by file data).
  [[nodiscard]] std::optional<std::size_t> va_to_offset(std::uint32_t va) const noexcept;
  /// Reads `n` bytes at a virtual address.
  [[nodiscard]] std::optional<std::span<const std::uint8_t>> read_va(std::uint32_t va, std::size_t n) const noexcept;
  [[nodiscard]] std::uint32_t offset_to_va(std::size_t off) const noexcept;  ///< 0 if outside sections.

 private:
  std::vector<std::uint8_t> bytes_;
  std::uint32_t image_base_ = 0, timestamp_ = 0, entry_rva_ = 0;
  std::vector<PeSection> sections_;
};

}  // namespace furn
