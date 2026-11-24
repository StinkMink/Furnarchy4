#include "furn/pe_image.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace furn {

namespace {
template <typename T>
bool rd(const std::vector<std::uint8_t>& b, std::size_t off, T& out) {
  if (off > b.size() || b.size() - off < sizeof(T)) return false;
  std::memcpy(&out, b.data() + off, sizeof(T));  // little-endian host assumed (x86/x64/arm64)
  return true;
}
}  // namespace

std::optional<PeImage> PeImage::from_file_bytes(std::vector<std::uint8_t> bytes, std::string* error) {
  auto fail = [&](const char* m) -> std::optional<PeImage> {
    if (error) *error = m;
    return std::nullopt;
  };
  std::uint16_t mz = 0;
  std::uint32_t pe_off = 0;
  if (!rd(bytes, 0, mz) || mz != 0x5A4D) return fail("not an MZ executable");
  if (!rd(bytes, 0x3C, pe_off)) return fail("truncated DOS header");
  std::uint32_t sig = 0;
  if (!rd(bytes, pe_off, sig) || sig != 0x00004550) return fail("missing PE signature");
  std::uint16_t machine = 0, nsec = 0, opt_size = 0;
  std::uint32_t ts = 0;
  if (!rd(bytes, pe_off + 4, machine) || !rd(bytes, pe_off + 6, nsec) || !rd(bytes, pe_off + 8, ts) ||
      !rd(bytes, pe_off + 20, opt_size))
    return fail("truncated COFF header");
  if (machine != 0x014C) return fail("not an x86 image");
  const std::size_t opt = pe_off + 24;
  std::uint16_t magic = 0;
  if (!rd(bytes, opt, magic) || magic != 0x10B) return fail("not PE32");
  PeImage img;
  img.timestamp_ = ts;
  if (!rd(bytes, opt + 16, img.entry_rva_) || !rd(bytes, opt + 28, img.image_base_))
    return fail("truncated optional header");
  std::size_t sh = opt + opt_size;
  for (unsigned i = 0; i < nsec; ++i, sh += 40) {
    PeSection s;
    char name[9] = {};
    if (sh + 40 > bytes.size()) return fail("truncated section table");
    std::memcpy(name, bytes.data() + sh, 8);
    s.name = name;
    rd(bytes, sh + 8, s.virtual_size);
    rd(bytes, sh + 12, s.rva);
    rd(bytes, sh + 16, s.raw_size);
    rd(bytes, sh + 20, s.raw_offset);
    rd(bytes, sh + 36, s.characteristics);
    img.sections_.push_back(std::move(s));
  }
  img.bytes_ = std::move(bytes);
  return img;
}

std::optional<PeImage> PeImage::load(const std::filesystem::path& path, std::string* error) {
  std::FILE* f = std::fopen(path.string().c_str(), "rb");
  if (!f) {
    if (error) *error = "cannot open " + path.string();
    return std::nullopt;
  }
  std::vector<std::uint8_t> data;
  std::uint8_t buf[65536];
  for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) data.insert(data.end(), buf, buf + n);
  std::fclose(f);
  return from_file_bytes(std::move(data), error);
}

std::span<const std::uint8_t> PeImage::section_data(const PeSection& s) const noexcept {
  if (s.raw_offset >= bytes_.size()) return {};
  const std::size_t n = std::min<std::size_t>(s.raw_size, bytes_.size() - s.raw_offset);
  return {bytes_.data() + s.raw_offset, n};
}

std::optional<std::size_t> PeImage::va_to_offset(std::uint32_t va) const noexcept {
  if (va < image_base_) return std::nullopt;
  const std::uint32_t rva = va - image_base_;
  for (const auto& s : sections_) {
    if (rva >= s.rva && rva - s.rva < s.raw_size) {
      const std::size_t off = s.raw_offset + (rva - s.rva);
      if (off < bytes_.size()) return off;
    }
  }
  return std::nullopt;
}

std::optional<std::span<const std::uint8_t>> PeImage::read_va(std::uint32_t va, std::size_t n) const noexcept {
  const auto off = va_to_offset(va);
  if (!off || bytes_.size() - *off < n) return std::nullopt;
  return std::span<const std::uint8_t>(bytes_.data() + *off, n);
}

std::uint32_t PeImage::offset_to_va(std::size_t off) const noexcept {
  for (const auto& s : sections_)
    if (off >= s.raw_offset && off - s.raw_offset < s.raw_size)
      return image_base_ + s.rva + static_cast<std::uint32_t>(off - s.raw_offset);
  return 0;
}

}  // namespace furn
